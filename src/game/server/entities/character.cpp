/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "character.h"

#include "laser.h"
#include "pickup.h"
#include "projectile.h"

#include <antibot/antibot_data.h>

#include <base/dbg.h>
#include <base/log.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/time.h>
#include <base/vmath.h>

#include <engine/antibot.h>
#include <engine/console.h>
#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>
#include <generated/protocol7.h>
#include <generated/server_data.h>

#include <game/alloc.h>
#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>
#include <game/quad_data.h>
#include <game/race_state.h>
#include <game/server/entity.h>
#include <game/server/foxnet/component.h>
#include <game/server/foxnet/components/accounts/accounts.h>
#include <game/server/foxnet/cosmetics/headitem.h>
#include <game/server/foxnet/cosmetics/laserdeath.h>
#include <game/server/foxnet/cosmetics/spawn_solo_indicator.h>
#include <game/server/foxnet/entities/custom_projectile.h>
#include <game/server/foxnet/entities/gun_projectile.h>
#include <game/server/foxnet/entities/light_saber.h>
#include <game/server/foxnet/entities/meteor.h>
#include <game/server/foxnet/entities/pickupdrop.h>
#include <game/server/foxnet/entities/portal.h>
#include <game/server/foxnet/item_registry.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>
#include <game/server/save.h>
#include <game/server/score.h>
#include <game/server/scoreworker.h>
#include <game/server/teams.h>
#include <game/team_state.h>
#include <game/teamscore.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include <limits>

MACRO_ALLOC_POOL_ID_IMPL(CCharacter, MAX_CLIENTS)

// Character, "physical" player's part
CCharacter::CCharacter(CGameWorld *pWorld, int MapIdx, CNetObj_PlayerInput LastInput) noexcept :
	CEntity(pWorld, MapIdx, CGameWorld::ENTTYPE_CHARACTER, false, vec2(0, 0), CCharacterCore::PhysicalSize())
{
	m_Health = 0;
	m_Armor = 0;
	m_TriggeredEvents7 = 0;
	m_StrongWeakId = 0;

	m_Input = LastInput;
	// never initialize both to zero
	m_Input.m_TargetX = 0;
	m_Input.m_TargetY = -1;

	m_LatestPrevPrevInput = m_LatestPrevInput = m_LatestInput = m_PrevInput = m_SavedInput = m_Input;

	m_TimeCpBroadcastEndTick = 0;
	m_LastTimeCp = -1;
	m_LastTimeCpBroadcasted = -1;
	for(float &CurrentTimeCp : m_aCurrentTimeCp)
	{
		CurrentTimeCp = 0.0f;
	}

	// <FoxNet
	m_IsRainbowHooked = false;
	m_TuneZoneOverride = -1;
	m_InSnake = false;
	// FoxNet>

	for(auto &Id : m_aUntranslatedId)
		Id = Server()->SnapNewId();
}

CCharacter::~CCharacter()
{
	for(auto Id : m_aUntranslatedId)
		if(Id)
			Server()->SnapFreeId(*Id);
	m_Spider.FreeIds(); // FoxNet
}

void CCharacter::Reset()
{
	StopRecording();
	Destroy();
}

bool CCharacter::Spawn(CPlayer *pPlayer, vec2 Pos)
{
	m_EmoteStop = -1;
	m_LastAction = -1;
	m_LastWeapon = WEAPON_HAMMER;
	m_QueuedWeapon = -1;
	m_LastRefillJumps = false;
	m_LastPenalty = false;
	m_LastBonus = false;

	m_TeleGunTeleport = false;
	m_IsBlueTeleGunTeleport = false;

	m_pPlayer = pPlayer;
	m_Pos = Pos;

	mem_zero(&m_LatestPrevPrevInput, sizeof(m_LatestPrevPrevInput));
	m_LatestPrevPrevInput.m_TargetY = -1;
	m_NumInputs = 0;
	m_SpawnTick = Server()->Tick();
	m_WeaponChangeTick = Server()->Tick();
	Antibot()->OnSpawn(m_pPlayer->GetCid());

	m_Core.Reset();
	m_Core.Init(&GameServer()->m_World.m_Core, Collision());
	m_Core.m_ActiveWeapon = WEAPON_GUN;
	m_Core.m_Pos = m_Pos;
	m_Core.m_Id = m_pPlayer->GetCid();
	m_Core.m_MultiMapIdx = MultiMapIdx();
	int TuneZone = Collision()->IsTune(Collision()->GetMapIndex(Pos));
	m_Core.m_Tuning = TuningList()[TuneZone];
	GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = &m_Core;

	m_ReckoningTick = 0;
	m_SendCore = CCharacterCore();
	m_ReckoningCore = CCharacterCore();

	GameServer()->m_World.InsertEntity(this);
	m_Alive = true;

	GameServer()->m_pController->OnCharacterSpawn(this);
	GameServer()->m_Quests.OnCharacterSpawned(this); // FoxNet

	DDRaceInit();

	m_TuneZone = TuneZone;
	m_TuneZoneOld = -1; // no zone leave msg on spawn
	m_NeededFaketuning = 0; // reset fake tunings on respawn and send the client
	SendZoneMsgs(); // we want a entermessage also on spawn
	GameServer()->SendTuningParams(m_pPlayer->GetCid(), m_TuneZone);

	TrySetRescue(RESCUEMODE_MANUAL);
	if(!g_Config.m_DcRecordsWebhookUrl[0])
		Server()->StartRecord(m_pPlayer->GetCid());

	int Team = GameServer()->m_aTeamMapping[m_pPlayer->GetCid()];

	if(Team != -1)
	{
		GameServer()->m_pController->Teams().SetForceCharacterTeam(m_pPlayer->GetCid(), Team);
		GameServer()->m_aTeamMapping[m_pPlayer->GetCid()] = -1;

		if(GameServer()->m_apSavedTeams[Team])
		{
			GameServer()->m_apSavedTeams[Team]->Load(GameServer(), Team, true, true);
			delete GameServer()->m_apSavedTeams[Team];
			GameServer()->m_apSavedTeams[Team] = nullptr;
		}

		if(GameServer()->m_apSavedTees[m_pPlayer->GetCid()])
		{
			GameServer()->m_apSavedTees[m_pPlayer->GetCid()]->Load(m_pPlayer->GetCharacter(), Team);
			delete GameServer()->m_apSavedTees[m_pPlayer->GetCid()];
			GameServer()->m_apSavedTees[m_pPlayer->GetCid()] = nullptr;
		}
	}
	// <FoxNet
	FoxNetSpawn();
	// FoxNet>

	return true;
}

void CCharacter::Destroy()
{
	GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = nullptr;
	m_Alive = false;
	SetSolo(false);
	SetSpawnSolo(false); // FoxNet
}

void CCharacter::SetWeapon(int W)
{
	if(W == m_Core.m_ActiveWeapon)
		return;

	m_LastWeapon = m_Core.m_ActiveWeapon;
	m_QueuedWeapon = -1;
	SetActiveWeapon(W);
	GameServer()->CreateSound(m_Pos, SOUND_WEAPON_SWITCH, TeamMask());

	if(m_Core.m_ActiveWeapon < 0 || m_Core.m_ActiveWeapon >= NUM_EXTRA_WEAPONS)
		SetActiveWeapon(WEAPON_NONE); // <FoxNet>
}

void CCharacter::SetJetpack(bool Active)
{
	m_Core.m_Jetpack = Active;
}

void CCharacter::SetEndlessJump(bool Active)
{
	m_Core.m_EndlessJump = Active;
}

void CCharacter::SetJumps(int Jumps)
{
	m_Core.m_Jumps = Jumps;
}

void CCharacter::SetSolo(bool Solo)
{
	m_Core.m_Solo = Solo;
	Teams()->m_Core.SetSolo(m_pPlayer->GetCid(), Solo);
}

void CCharacter::SetSuper(bool Super)
{
	// Disable invincible mode before activating super mode. Both modes active at the same time wouldn't necessarily break anything but it's not useful.
	if(Super)
		SetInvincible(false);

	bool WasSuper = m_Core.m_Super;
	m_Core.m_Super = Super;
	if(Super && !WasSuper)
	{
		m_TeamBeforeSuper = Team();
		char aError[512];
		if(!Teams()->SetCharacterTeam(GetPlayer()->GetCid(), TEAM_SUPER, aError, sizeof(aError)))
			log_error("character", "failed to set super: %s", aError);
		m_DDRaceState = ERaceState::CHEATED;
	}
	else if(!Super && WasSuper)
	{
		Teams()->SetForceCharacterTeam(GetPlayer()->GetCid(), m_TeamBeforeSuper);
	}
}

void CCharacter::SetInvincible(bool Invincible)
{
	// Disable super mode before activating invincible mode. Both modes active at the same time wouldn't necessarily break anything but it's not useful.
	if(Invincible)
		SetSuper(false);

	m_Core.m_Invincible = Invincible;
	if(Invincible)
		Unfreeze();

	SetEndlessJump(Invincible);
}

void CCharacter::SetCollisionDisabled(bool CollisionDisabled)
{
	m_Core.m_CollisionDisabled = CollisionDisabled;
}

void CCharacter::SetHookHitDisabled(bool HookHitDisabled)
{
	m_Core.m_HookHitDisabled = HookHitDisabled;
}

void CCharacter::SetLiveFrozen(bool Active)
{
	m_Core.m_LiveFrozen = Active;
}

void CCharacter::SetDeepFrozen(bool Active)
{
	m_Core.m_DeepFrozen = Active;
}

void CCharacter::SetTelegunGun(bool Active)
{
	m_Core.m_HasTelegunGun = Active;
}

void CCharacter::SetTelegunGrenade(bool Active)
{
	m_Core.m_HasTelegunGrenade = Active;
}

void CCharacter::SetTelegunLaser(bool Active)
{
	m_Core.m_HasTelegunLaser = Active;
}

bool CCharacter::IsGrounded()
{
	int HitQuadId = -1;
	bool Standing = false;
	if(Collision()->IsOnGround(m_Pos, GetProximityRadius(), &HitQuadId))
		Standing = true;

	if(Standing && HitQuadId < 0)
		return true;

	int MoveRestrictionsBelow = Collision()->GetMoveRestrictions(m_Pos + vec2(0, GetProximityRadius() / 2 + 4), 0.0f);
	return (MoveRestrictionsBelow & CANTMOVE_DOWN) != 0;
}

void CCharacter::HandleJetpack()
{
	if(m_Core.m_ActiveWeapon < 0)
		return;

	vec2 Direction = normalize(vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY));

	bool FullAuto = false;
	if(m_Core.m_ActiveWeapon == WEAPON_GRENADE || m_Core.m_ActiveWeapon == WEAPON_SHOTGUN || m_Core.m_ActiveWeapon == WEAPON_LASER)
		FullAuto = true;
	if(m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN)
		FullAuto = true;

	// check if we gonna fire
	bool WillFire = false;
	if(CountInput(m_LatestPrevInput.m_Fire, m_LatestInput.m_Fire).m_Presses)
		WillFire = true;

	if(FullAuto && (m_LatestInput.m_Fire & 1) && m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo)
		WillFire = true;

	if(!WillFire)
		return;

	// check for ammo
	if(!m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo || m_FreezeTime)
	{
		return;
	}

	switch(m_Core.m_ActiveWeapon)
	{
	case WEAPON_GUN:
	{
		if(m_Core.m_Jetpack)
		{
			float Strength = GetCurrentTuning()->m_JetpackStrength;
			TakeDamage(Direction * -1.0f * (Strength / 100.0f / 6.11f), 0, m_pPlayer->GetCid(), m_Core.m_ActiveWeapon);
		}
	}
	}
}

void CCharacter::HandleNinja()
{
	if(m_Core.m_ActiveWeapon != WEAPON_NINJA)
		return;

	if((Server()->Tick() - m_Core.m_Ninja.m_ActivationTick) > (g_pData->m_Weapons.m_Ninja.m_Duration * Server()->TickSpeed() / 1000))
	{
		// time's up, return
		RemoveNinja();
		return;
	}

	int NinjaTime = m_Core.m_Ninja.m_ActivationTick + (g_pData->m_Weapons.m_Ninja.m_Duration * Server()->TickSpeed() / 1000) - Server()->Tick();

	if(NinjaTime % Server()->TickSpeed() == 0 && NinjaTime / Server()->TickSpeed() <= 5)
	{
		GameServer()->CreateDamageInd(m_Pos, 0, NinjaTime / Server()->TickSpeed(), TeamMask() & GameServer()->ClientsMaskExcludeClientVersionAndHigher(VERSION_DDNET_NEW_HUD));
	}

	GameServer()->m_pController->SetArmorProgress(this, NinjaTime);

	// force ninja Weapon
	SetWeapon(WEAPON_NINJA);

	m_Core.m_Ninja.m_CurrentMoveTime--;

	if(m_Core.m_Ninja.m_CurrentMoveTime == 0)
	{
		// reset velocity
		m_Core.m_Vel = m_Core.m_Ninja.m_ActivationDir * m_Core.m_Ninja.m_OldVelAmount;
	}

	if(m_Core.m_Ninja.m_CurrentMoveTime > 0)
	{
		// Set velocity
		m_Core.m_Vel = m_Core.m_Ninja.m_ActivationDir * g_pData->m_Weapons.m_Ninja.m_Velocity;
		vec2 OldPos = m_Pos;
		vec2 GroundElasticity = vec2(
			GetCurrentTuning()->m_GroundElasticityX,
			GetCurrentTuning()->m_GroundElasticityY);

		Collision()->MoveBox(&m_Core.m_Pos, &m_Core.m_Vel, vec2(GetProximityRadius(), GetProximityRadius()), GroundElasticity);

		// reset velocity so the client doesn't predict stuff
		ResetVelocity();

		// check if we Hit anything along the way
		{
			CEntity *apEnts[MAX_CLIENTS];
			float Radius = GetProximityRadius() * 2.0f;
			int Num = GameServer()->m_World.FindEntities(OldPos, Radius, apEnts, Server()->MaxClients(), CGameWorld::ENTTYPE_CHARACTER, MultiMapIdx());

			// check that we're not in solo part
			if(Teams()->m_Core.GetSolo(m_pPlayer->GetCid()))
				return;
			// <FoxNet
			if(m_Core.m_SpawnSolo)
				return;
			// FoxNet>

			for(int i = 0; i < Num; ++i)
			{
				auto *pChr = static_cast<CCharacter *>(apEnts[i]);
				if(pChr == this)
					continue;

				// Don't hit players in other teams
				if(Team() != pChr->Team())
					continue;

				const int ClientId = pChr->m_pPlayer->GetCid();

				// Don't hit players in solo parts
				if(Teams()->m_Core.GetSolo(ClientId) || pChr->m_Core.m_SpawnSolo)
					continue;
				// <FoxNet
				if(Core()->m_Passive)
					continue;
				if(pChr && pChr->Core()->m_Passive)
					continue;
				if(pChr && !pChr->Core()->m_Hittable)
					continue;
				if(MultiMapIdx() != pChr->MultiMapIdx() && !g_Config.m_SvMultimapAllowInteraction)
					continue;
				// FoxNet>
				// Make sure we haven't hit this object during this ninja activation before.
				if(m_NinjaHitClients.test(ClientId))
					continue;

				// check so we are sufficiently close
				if(distance(pChr->m_Pos, m_Pos) > Radius)
					continue;

				// Hit a player, give them damage and stuffs...
				GameServer()->CreateSound(pChr->m_Pos, SOUND_NINJA_HIT, TeamMask());
				// set their velocity to fast upward (for now)
				m_NinjaHitClients.set(ClientId);

				pChr->TakeDamage(vec2(0, -10.0f), g_pData->m_Weapons.m_Ninja.m_pBase->m_Damage, m_pPlayer->GetCid(), WEAPON_NINJA);
			}
		}

		return;
	}
}

void CCharacter::DoWeaponSwitch()
{
	// make sure we can switch
	if(m_ReloadTimer != 0 || m_QueuedWeapon == -1)
		return;
	if(m_Core.m_aWeapons[WEAPON_NINJA].m_Got || !m_Core.m_aWeapons[m_QueuedWeapon].m_Got)
		return;

	// switch Weapon
	SetWeapon(m_QueuedWeapon);
	// <FoxNet
	UpdateWeaponIndicator();
	// FoxNet>
}

void CCharacter::HandleWeaponSwitch()
{
	int WantedWeapon = m_Core.m_ActiveWeapon;
	if(m_QueuedWeapon != -1)
		WantedWeapon = m_QueuedWeapon;

	bool Anything = false;
	for(int i = 0; i < NUM_EXTRA_WEAPONS - 1; ++i)
		if(m_Core.m_aWeapons[i].m_Got)
			Anything = true;
	if(!Anything)
		return;
	// select Weapon
	int Next = CountInput(m_LatestPrevInput.m_NextWeapon, m_LatestInput.m_NextWeapon).m_Presses;
	int Prev = CountInput(m_LatestPrevInput.m_PrevWeapon, m_LatestInput.m_PrevWeapon).m_Presses;

	if(Next < 128) // make sure we only try sane stuff
	{
		while(Next) // Next Weapon selection
		{
			WantedWeapon = (WantedWeapon + 1) % NUM_EXTRA_WEAPONS;
			if(m_Core.m_aWeapons[WantedWeapon].m_Got)
				Next--;
		}
	}

	if(Prev < 128) // make sure we only try sane stuff
	{
		while(Prev) // Prev Weapon selection
		{
			WantedWeapon = (WantedWeapon - 1) < 0 ? NUM_EXTRA_WEAPONS - 1 : WantedWeapon - 1;
			if(m_Core.m_aWeapons[WantedWeapon].m_Got)
				Prev--;
		}
	}

	// Direct Weapon selection
	if(m_LatestInput.m_WantedWeapon)
		WantedWeapon = m_Input.m_WantedWeapon - 1;
	if(WantedWeapon < 0 || WantedWeapon >= NUM_EXTRA_WEAPONS)
	{
		DoWeaponSwitch();
		return;
	}

	// check for insane values
	if(WantedWeapon >= 0 && WantedWeapon < NUM_EXTRA_WEAPONS && WantedWeapon != m_Core.m_ActiveWeapon && m_Core.m_aWeapons[WantedWeapon].m_Got)
		m_QueuedWeapon = WantedWeapon;

	if(!m_Core.m_aWeapons[WantedWeapon].m_Got)
	{
		// Find another weapon with same weapon type
		bool Found = false;
		for(int i = 0; i < NUM_EXTRA_WEAPONS; i++)
		{
			const int WantedWeaponType = GameServer()->GetWeaponType(WantedWeapon);
			if(m_Core.m_aWeapons[i].m_Got && GameServer()->GetWeaponType(i) == WantedWeaponType)
			{
				m_QueuedWeapon = i;
				Found = true;
				break;
			}
		}

		// <FoxNet
		// Nothing of that type, so a ninja typed weapon answers the empty slot instead. The client
		// has no +weapon6, so that slot is the only way to select one by key at all. A real ninja
		// never gets here, having one makes DoWeaponSwitch() refuse every switch anyway.
		if(!Found)
		{
			for(int i = 0; i < NUM_EXTRA_WEAPONS; i++)
			{
				if(m_Core.m_aWeapons[i].m_Got && GameServer()->GetWeaponType(i) == WEAPON_NINJA)
				{
					m_QueuedWeapon = i;
					break;
				}
			}
		}
		// FoxNet>
	}
	DoWeaponSwitch();
}

void CCharacter::FireWeapon()
{
	if(m_ReloadTimer != 0)
	{
		if(m_LatestInput.m_Fire & 1)
		{
			Antibot()->OnHammerFireReloading(m_pPlayer->GetCid());
		}
		return;
	}

	DoWeaponSwitch();
	vec2 MouseTarget = vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY);
	vec2 Direction = normalize(MouseTarget);

	bool FullAuto = false;
	if(m_Core.m_ActiveWeapon == WEAPON_GRENADE || m_Core.m_ActiveWeapon == WEAPON_SHOTGUN || m_Core.m_ActiveWeapon == WEAPON_LASER)
		FullAuto = true;
	if(m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN)
		FullAuto = true;
	// allow firing directly after coming out of freeze or being unfrozen
	// by something
	if(m_FrozenLastTick)
		FullAuto = true;

	// don't fire hammer when player is deep and sv_deepfly is disabled
	if(!g_Config.m_SvDeepfly && m_Core.m_ActiveWeapon == WEAPON_HAMMER && m_Core.m_DeepFrozen)
		return;

	// <FoxNet
	if(const CCustomWeaponInfo *pWeaponInfo = GetCustomWeaponInfo(m_Core.m_ActiveWeapon); pWeaponInfo && pWeaponInfo->m_AutoFire)
		FullAuto = true;
	// FoxNet>

	// check if we gonna fire
	bool WillFire = false;
	if(CountInput(m_LatestPrevInput.m_Fire, m_LatestInput.m_Fire).m_Presses)
		WillFire = true;

	if(FullAuto && (m_LatestInput.m_Fire & 1) && m_Core.m_ActiveWeapon >= 0 && m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo)
		WillFire = true;

	if(!WillFire)
	{
		CosmeticAutoFire(); // FoxNet
		return;
	}

	if(m_FreezeTime)
	{
		// Timer stuff to avoid shrieking orchestra caused by unfreeze-plasma
		if(m_PainSoundTimer <= 0 && !(m_LatestPrevInput.m_Fire & 1))
		{
			m_PainSoundTimer = 1 * Server()->TickSpeed();
			GameServer()->CreateSound(m_Pos, SOUND_PLAYER_PAIN_LONG, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
		}
		return;
	}

	// check for ammo
	if(m_Core.m_ActiveWeapon < 0 || !m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo)
		return;

	for(CServerComponent *pComponent : GameServer()->m_vpComponents)
	{
		if(!pComponent->OnCharacterFire(this, m_Core.m_ActiveWeapon))
			return;
	}

	vec2 ProjStartPos = m_Pos + Direction * GetProximityRadius() * 0.75f;

	switch(m_Core.m_ActiveWeapon)
	{
	case WEAPON_HAMMER:
	{
		GameServer()->CreateSound(m_Pos, SOUND_HAMMER_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)

		Antibot()->OnHammerFire(m_pPlayer->GetCid());
		// <FoxNet
		if(m_Core.m_Passive)
			break;
		// FoxNet>

		if(m_Core.m_HammerHitDisabled)
			break;

		if(!GetCurrentTuning()->m_PlayerHammering)
			break;

		float Strength = GetCurrentTuning()->m_HammerStrength;

		if(g_Config.m_SvWeaponDropsHammerable)
			GameServer()->OnHammerHit(this, ProjStartPos, Strength);

		CEntity *apEnts[MAX_CLIENTS];
		int Hits = 0;
		int Num = GameServer()->m_World.FindEntities(ProjStartPos, GetProximityRadius() * 0.5f, apEnts, Server()->MaxClients(), CGameWorld::ENTTYPE_CHARACTER, MultiMapIdx());

		for(int i = 0; i < Num; ++i)
		{
			auto *pTarget = static_cast<CCharacter *>(apEnts[i]);

			// if ((pTarget == this) || Collision()->IntersectLine(ProjStartPos, pTarget->m_Pos, NULL, NULL))
			if((pTarget == this || (pTarget->IsAlive() && !CanCollide(pTarget->GetPlayer()->GetCid()))))
				continue;
			// <FoxNet
			if(pTarget->Core()->m_Passive)
				continue;
			if(!pTarget->Core()->m_Hittable)
				continue;
			if(MultiMapIdx() != pTarget->MultiMapIdx() && !g_Config.m_SvMultimapAllowInteraction)
				continue;
			// FoxNet>

			// set their velocity to fast upward (for now)
			if(length(pTarget->m_Pos - ProjStartPos) > 0.0f)
				GameServer()->CreateHammerHit(pTarget->m_Pos - normalize(pTarget->m_Pos - ProjStartPos) * GetProximityRadius() * 0.5f, TeamMask());
			else
				GameServer()->CreateHammerHit(ProjStartPos, TeamMask());

			vec2 Dir;
			if(length(pTarget->m_Pos - m_Pos) > 0.0f)
				Dir = normalize(pTarget->m_Pos - m_Pos);
			else
				Dir = vec2(0.f, -1.f);

			vec2 Temp = pTarget->m_Core.m_Vel + normalize(Dir + vec2(0.f, -1.1f)) * 10.0f;
			Temp = ClampVel(pTarget->m_MoveRestrictions, Temp);
			Temp -= pTarget->m_Core.m_Vel;
			pTarget->TakeDamage((vec2(0.f, -1.0f) + Temp) * Strength, g_pData->m_Weapons.m_Hammer.m_pBase->m_Damage,
				m_pPlayer->GetCid(), m_Core.m_ActiveWeapon);
			pTarget->Unfreeze();

			Antibot()->OnHammerHit(m_pPlayer->GetCid(), pTarget->GetPlayer()->GetCid());

			for(CServerComponent *pComponent : GameServer()->m_vpComponents)
				pComponent->OnCharacterHammerHit(m_pPlayer->GetCid(), pTarget->GetPlayer()->GetCid());

			Hits++;
		}

		// if we Hit anything, we have to wait for the reload
		if(Hits != 0)
		{
			float FireDelay = GetCurrentTuning()->m_HammerHitFireDelay;
			m_ReloadTimer = FireDelay * Server()->TickSpeed() / 1000;
		}
	}
	break;

	case WEAPON_GUN:
	{
		DoGunFire(ProjStartPos, Direction, MouseTarget);
	}
	break;

	case WEAPON_SHOTGUN:
	{
		float LaserReach = GetCurrentTuning()->m_LaserReach;

		new CLaser(&GameServer()->m_World, MultiMapIdx(), m_Pos, Direction, LaserReach, m_pPlayer->GetCid(), WEAPON_SHOTGUN);
		GameServer()->CreateSound(m_Pos, SOUND_SHOTGUN_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
	}
	break;

	case WEAPON_GRENADE:
	{
		// <FoxNet
		if(GetCurrentTuning()->m_TeleGrenade) // KoG Compatibility
		{
			bool Teleported = false;
			std::vector<CEntity *> vpEntities = GameWorld()->FindEntitiesWithOwner(CGameWorld::ENTTYPE_PROJECTILE, GetPlayer()->GetCid());
			std::vector<CProjectile *> vpGrenades;
			for(CEntity *pEnt : vpEntities)
			{
				if(auto *pProj = dynamic_cast<CProjectile *>(pEnt))
				{
					if(pProj->Type() == WEAPON_GRENADE)
						vpGrenades.push_back(pProj);
				}
			}
			if(!vpGrenades.empty())
			{
				for(const auto &pGren : vpGrenades)
				{
					float Pt = (Server()->Tick() - pGren->StartTick() - 1) / (float)Server()->TickSpeed();
					float Ct = (Server()->Tick() - pGren->StartTick()) / (float)Server()->TickSpeed();
					vec2 PrevPos = pGren->GetPos(Pt);
					vec2 CurPos = pGren->GetPos(Ct);
					vec2 ColPos;
					if(!pGren->GetNearestAirPos(CurPos, PrevPos, &ColPos))
					{
						if(!pGren->GetNearestAirPos(PrevPos, PrevPos, &ColPos))
							break;
					}
					pGren->Reset();
					ForceSetPos(ColPos);
					// And Set PrevPos so GetMapIndices doesn't freak out
					m_PrevPos = ColPos;
					ResetVelocity();
					ReleaseHook();

					GameServer()->CreateSound(ColPos, SOUND_WEAPON_SPAWN, TeamMask());
					GameServer()->CreateDeath(ColPos, m_pPlayer->GetCid(), TeamMask());
					Teleported = true;
					break;
				}
			}
			if(Teleported)
				break;
		}
		// FoxNet>

		int Lifetime = (int)(Server()->TickSpeed() * GetCurrentTuning()->m_GrenadeLifetime);

		new CProjectile(
			GameWorld(),
			MultiMapIdx(),
			WEAPON_GRENADE, // Type
			m_pPlayer->GetCid(), // Owner
			ProjStartPos, // Pos
			Direction, // Dir
			Lifetime, // Span
			false, // Freeze
			true, // Explosive
			SOUND_GRENADE_EXPLODE, // SoundImpact
			MouseTarget // MouseTarget
		);

		GameServer()->CreateSound(m_Pos, SOUND_GRENADE_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
	}
	break;

	case WEAPON_LASER:
	{
		float LaserReach = GetCurrentTuning()->m_LaserReach;

		new CLaser(GameWorld(), MultiMapIdx(), m_Pos, Direction, LaserReach, m_pPlayer->GetCid(), WEAPON_LASER);
		GameServer()->CreateSound(m_Pos, SOUND_LASER_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
	}
	break;

	case WEAPON_NINJA:
	{
		// Reset hit objects for this ninja activation.
		m_NinjaHitClients.reset();

		m_Core.m_Ninja.m_ActivationDir = Direction;
		m_Core.m_Ninja.m_CurrentMoveTime = g_pData->m_Weapons.m_Ninja.m_Movetime * Server()->TickSpeed() / 1000;

		// clamp to prevent massive MoveBox calculation lag with SG bug
		m_Core.m_Ninja.m_OldVelAmount = std::clamp(length(m_Core.m_Vel), 0.0f, 6000.0f);

		GameServer()->CreateSound(m_Pos, SOUND_NINJA_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
	}
	break;
		// <FoxNet
	case WEAPON_TELEKINESIS:
	{
		GetPlayer()->DoTelekinesis();
	}
	break;

	case WEAPON_HEARTGUN:
	{
		new CCustomProjectile(
			GameWorld(),
			m_pPlayer->GetCid(), // owner
			ProjStartPos, // pos
			Direction, // dir
			false, // explosive
			false, // freeze
			false, // unfreeze
			POWERUP_HEALTH // type
		);
		GameServer()->CreateSound(m_Pos, SOUND_PICKUP_HEALTH, TeamMask());
	}
	break;

	case WEAPON_LIGHTSABER:
	{
		if(!m_pLightSaber)
			m_pLightSaber = new(m_pPlayer->GetCid()) CLightSaber(GameWorld(), m_pPlayer->GetCid(), m_Pos);
		if(m_pLightSaber)
			m_pLightSaber->OnFire();
	}
	break;

	case WEAPON_PORTALGUN:
	{
		if(!m_pPortal)
			m_pPortal = new(m_pPlayer->GetCid()) CPortal(GameWorld(), m_pPlayer->GetCid(), m_Pos);
		if(m_pPortal)
			m_pPortal->OnFire();
	}
	break;

	case WEAPON_METEOR:
	{
		new CMeteor(GameWorld(), m_pPlayer->GetCid(), GetCursorPos());
		GameServer()->CreateSound(m_Pos, SOUND_LASER_BOUNCE, TeamMask());
	}
	break;
		// FoxNet>
	}

	m_AttackTick = Server()->Tick();

	// -1 is no weapon, handled here so pain sound still plays when firing in freeze
	if(!m_ReloadTimer && m_Core.m_ActiveWeapon != -1)
	{
		// <FoxNet
		float FireDelay = GetFireDelay(Core()->m_ActiveWeapon);
		// m_ReloadTimer = GetTuning(m_TuneZone)->GetWeaponFireDelay(m_Core.m_ActiveWeapon) * Server()->TickSpeed();
		m_ReloadTimer = FireDelay * Server()->TickSpeed() / 1000;
		// FoxNet>
	}
}
// <FoxNet
void CCharacter::CosmeticAutoFire()
{
	if(!GetPlayer()->Cosmetics()->m_GunAutoFire || GetPlayer()->CosmeticsHidden() || HasTelegunGun())
		return;
	if(m_Core.m_ActiveWeapon != WEAPON_GUN || !m_Core.m_aWeapons[WEAPON_GUN].m_Ammo || !(m_LatestInput.m_Fire & 1))
		return;
	if(m_FreezeTime || Server()->Tick() < m_NextCosmeticFireTick)
		return;

	const vec2 MouseTarget = vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY);
	const vec2 Direction = normalize(MouseTarget);
	DoGunFire(m_Pos + Direction * GetProximityRadius() * 0.75f, Direction, MouseTarget, true);

	m_CosmeticAttackTick = Server()->Tick();
	m_NextCosmeticFireTick = Server()->Tick() + std::max(1, (int)(GetFireDelay(WEAPON_GUN) * Server()->TickSpeed() / 1000));
}

int CCharacter::SnapAttackTick(int SnappingClient)
{
	if(m_CosmeticAttackTick <= m_AttackTick)
		return m_AttackTick;
	if(SnappingClient != SERVER_DEMO_CLIENT && !GameServer()->m_apPlayers[SnappingClient]->ShowsCosmetic(EItemType::Gun, GetPlayer()->GetCid()))
		return m_AttackTick;
	return m_CosmeticAttackTick;
}

float CCharacter::GetFireDelay(int Weapon)
{
	switch(Weapon)
	{
	case WEAPON_NONE: return 0.0f; // shows no weapon - meaning no delay since it does nothing
	case WEAPON_HAMMER: return (float)GetCurrentTuning()->m_HammerFireDelay;
	case WEAPON_GUN: return (float)GetCurrentTuning()->m_GunFireDelay;
	case WEAPON_SHOTGUN: return (float)GetCurrentTuning()->m_ShotgunFireDelay;
	case WEAPON_GRENADE: return (float)GetCurrentTuning()->m_GrenadeFireDelay;
	case WEAPON_LASER: return (float)GetCurrentTuning()->m_LaserFireDelay;
	case WEAPON_NINJA: return (float)GetCurrentTuning()->m_NinjaFireDelay;
	default:
		if(GetCustomWeaponInfo(Weapon))
			return GetCurrentTuning()->GetCustomWeaponFireDelay(Weapon);
		dbg_assert(false, "invalid weapon");
		return 0.0f; // this value should not be reached
	}
}

// FoxNet>
void CCharacter::HandleWeapons()
{
	// ninja
	HandleNinja();
	HandleJetpack();

	if(m_PainSoundTimer > 0)
		m_PainSoundTimer--;

	// check reload timer
	if(m_ReloadTimer)
	{
		m_ReloadTimer--;
		return;
	}

	// fire Weapon, if wanted
	FireWeapon();
}

void CCharacter::GiveNinja()
{
	m_Core.m_Ninja.m_ActivationTick = Server()->Tick();
	m_Core.m_aWeapons[WEAPON_NINJA].m_Got = true;
	m_Core.m_aWeapons[WEAPON_NINJA].m_Ammo = -1;
	if(m_Core.m_ActiveWeapon != WEAPON_NINJA)
		m_LastWeapon = m_Core.m_ActiveWeapon;
	SetActiveWeapon(WEAPON_NINJA);

	// not used on ddrace
	// GameServer()->CreateSound(m_Pos, SOUND_PICKUP_NINJA, TeamMask());
}

void CCharacter::RemoveNinja()
{
	m_Core.m_Ninja.m_ActivationDir = vec2(0, 0);
	m_Core.m_Ninja.m_ActivationTick = 0;
	m_Core.m_Ninja.m_CurrentMoveTime = 0;
	m_Core.m_Ninja.m_OldVelAmount = 0;
	m_Core.m_aWeapons[WEAPON_NINJA].m_Got = false;
	m_Core.m_aWeapons[WEAPON_NINJA].m_Ammo = 0;
	SetActiveWeapon(m_LastWeapon);

	SetWeapon(m_Core.m_ActiveWeapon);
}

void CCharacter::SetEmote(int Emote, int Tick)
{
	m_EmoteType = Emote;
	m_EmoteStop = Tick;
}

int CCharacter::DetermineEyeEmote()
{
	const bool IsFrozen = m_Core.m_DeepFrozen || m_FreezeTime > 0 || m_Core.m_LiveFrozen;
	const bool HasNinjajetpack = m_pPlayer->m_NinjaJetpack && m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN;

	if(GetPlayer()->IsAfk() || GetPlayer()->IsPaused())
		return (m_Core.m_DeepFrozen || m_FreezeTime > 0) ? EMOTE_NORMAL : EMOTE_BLINK;
	if(m_EmoteType != EMOTE_NORMAL) // user manually set an eye emote using /emote
		return m_EmoteType;
	if(IsFrozen)
		return (m_Core.m_DeepFrozen || m_Core.m_LiveFrozen) ? EMOTE_PAIN : EMOTE_BLINK;
	if(HasNinjajetpack && !m_Core.m_DeepFrozen && m_FreezeTime == 0 && !m_Core.m_HasTelegunGun)
		return EMOTE_HAPPY;
	if(5 * Server()->TickSpeed() - ((Server()->Tick() - m_LastAction) % (5 * Server()->TickSpeed())) < 5)
		return EMOTE_BLINK;
	return EMOTE_NORMAL;
}

void CCharacter::OnPredictedInput(const CNetObj_PlayerInput *pNewInput)
{
	// check for changes
	if(mem_comp(&m_SavedInput, pNewInput, sizeof(CNetObj_PlayerInput)) != 0)
		m_LastAction = Server()->Tick();

	const int PrevTargetX = m_Input.m_TargetX;
	const int PrevTargetY = m_Input.m_TargetY;

	// copy new input
	mem_copy(&m_Input, pNewInput, sizeof(m_Input));

	// reset target due to spectator mode input not being in aim space
	if(pNewInput->m_PlayerFlags & PLAYERFLAG_SPEC_CAM)
	{
		m_Input.m_TargetX = PrevTargetX;
		m_Input.m_TargetY = PrevTargetY;
	}

	// it is not allowed to aim in the center
	if(m_Input.m_TargetX == 0 && m_Input.m_TargetY == 0)
		m_Input.m_TargetY = -1;

	mem_copy(&m_SavedInput, &m_Input, sizeof(m_SavedInput));
}

void CCharacter::OnDirectInput(const CNetObj_PlayerInput *pNewInput)
{
	mem_copy(&m_LatestPrevInput, &m_LatestInput, sizeof(m_LatestInput));
	mem_copy(&m_LatestInput, pNewInput, sizeof(m_LatestInput));
	m_NumInputs++;

	// reset target due to spectator mode input not being in aim space
	if(pNewInput->m_PlayerFlags & PLAYERFLAG_SPEC_CAM)
	{
		m_LatestInput.m_TargetX = m_LatestPrevInput.m_TargetX;
		m_LatestInput.m_TargetY = m_LatestPrevInput.m_TargetY;
	}

	// it is not allowed to aim in the center
	if(m_LatestInput.m_TargetX == 0 && m_LatestInput.m_TargetY == 0)
		m_LatestInput.m_TargetY = -1;

	Antibot()->OnDirectInput(m_pPlayer->GetCid());

	if(m_NumInputs > 1 && m_pPlayer->GetTeam() != TEAM_SPECTATORS)
	{
		HandleWeaponSwitch();
		FireWeapon();
	}

	mem_copy(&m_LatestPrevPrevInput, &m_LatestPrevInput, sizeof(m_LatestInput));
	mem_copy(&m_LatestPrevInput, &m_LatestInput, sizeof(m_LatestInput));
}

void CCharacter::ReleaseHook()
{
	m_Core.SetHookedPlayer(-1);
	m_Core.m_HookState = HOOK_RETRACTED;
	m_Core.m_TriggeredEvents |= COREEVENT_HOOK_RETRACT;
}

void CCharacter::ResetHook()
{
	ReleaseHook();
	m_Core.m_HookPos = m_Core.m_Pos;
}

void CCharacter::ResetInput()
{
	m_Input.m_Direction = 0;
	// simulate releasing the fire button
	if((m_Input.m_Fire & 1) != 0)
		m_Input.m_Fire++;
	m_Input.m_Fire &= INPUT_STATE_MASK;
	m_Input.m_Jump = 0;
	m_LatestPrevInput = m_LatestInput = m_Input;
}

void CCharacter::PreTick()
{
	if(m_StartTime > Server()->Tick())
	{
		// Prevent the player from getting a negative time
		// The main reason why this can happen is because of time penalty tiles
		// However, other reasons are hereby also excluded
		GameServer()->SendChatTarget(m_pPlayer->GetCid(), "You died of old age");
		Die(m_pPlayer->GetCid(), WEAPON_WORLD);
	}

	if(m_Paused)
		return;

	// set emote
	if(m_EmoteStop < Server()->Tick())
	{
		SetEmote(m_pPlayer->GetDefaultEmote(), -1);
	}

	DDRaceTick();

	Antibot()->OnCharacterTick(m_pPlayer->GetCid());

	m_Core.m_Input = m_Input;
	m_Core.Tick(true, !g_Config.m_SvNoWeakHook);
}

void CCharacter::Tick()
{
	if(g_Config.m_SvNoWeakHook)
	{
		if(m_Paused)
			return;

		m_Core.TickDeferred();
	}
	else
	{
		PreTick();
	}

	if(!m_PrevInput.m_Hook && m_Input.m_Hook && !(m_Core.m_TriggeredEvents & COREEVENT_HOOK_ATTACH_PLAYER))
	{
		Antibot()->OnHookAttach(m_pPlayer->GetCid(), false);
	}

	// handle Weapons
	HandleWeapons();
	// <FoxNet
	FoxNetTick();
	// FoxNet>
	DDRacePostCoreTick();

	if(m_Core.m_TriggeredEvents & COREEVENT_HOOK_ATTACH_PLAYER)
	{
		const int HookedPlayer = m_Core.HookedPlayer();
		if(HookedPlayer != -1 && GameServer()->m_apPlayers[HookedPlayer]->GetTeam() != TEAM_SPECTATORS)
		{
			Antibot()->OnHookAttach(m_pPlayer->GetCid(), true);
		}
	}

	// Previnput
	m_PrevInput = m_Input;

	m_PrevPos = m_Core.m_Pos;
}

void CCharacter::TickDeferred()
{
	// advance the dummy
	{
		CWorldCore TempWorld;
		m_ReckoningCore.Init(&TempWorld, Collision(), &Teams()->m_Core);
		m_ReckoningCore.m_Id = m_pPlayer->GetCid();
		m_ReckoningCore.m_Tuning = CTuningParams();
		m_ReckoningCore.Tick(false);
		m_ReckoningCore.Move();
		m_ReckoningCore.Quantize();
	}

	// lastsentcore
	vec2 StartPos = m_Core.m_Pos;
	vec2 StartVel = m_Core.m_Vel;
	bool StuckBefore = Collision()->TestBox(m_Core.m_Pos, CCharacterCore::PhysicalSizeVec2());

	m_Core.m_Id = m_pPlayer->GetCid();
	m_Core.m_MultiMapIdx = MultiMapIdx();
	MarkQuadSweepOrigin(m_Core.m_Pos, Server()->Tick()); // FoxNet
	m_Core.Move();
	bool StuckAfterMove = Collision()->TestBox(m_Core.m_Pos, CCharacterCore::PhysicalSizeVec2());
	m_Core.Quantize();
	bool StuckAfterQuant = Collision()->TestBox(m_Core.m_Pos, CCharacterCore::PhysicalSizeVec2());
	m_Pos = m_Core.m_Pos;

	if(!StuckBefore && (StuckAfterMove || StuckAfterQuant))
	{
		// Hackish solution to get rid of strict-aliasing warning
		union
		{
			float f;
			unsigned u;
		} StartPosX, StartPosY, StartVelX, StartVelY;

		StartPosX.f = StartPos.x;
		StartPosY.f = StartPos.y;
		StartVelX.f = StartVel.x;
		StartVelY.f = StartVel.y;

		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "STUCK!!! %d %d %d %f %f %f %f %x %x %x %x",
			StuckBefore,
			StuckAfterMove,
			StuckAfterQuant,
			StartPos.x, StartPos.y,
			StartVel.x, StartVel.y,
			StartPosX.u, StartPosY.u,
			StartVelX.u, StartVelY.u);
		GameServer()->Console()->Print(IConsole::OUTPUT_LEVEL_DEBUG, "game", aBuf);
	}

	{
		int Events = m_Core.m_TriggeredEvents;

		if(Events & COREEVENT_GROUND_JUMP)
			GameServer()->CreateSound(m_Pos, SOUND_PLAYER_JUMP, TeamMaskExceptSelfAndSixup());

		if(Events & COREEVENT_HOOK_ATTACH_PLAYER)
		{
			// <FoxNet
			OnPlayerHook();
			// FoxNet>
			GameServer()->CreateSound(m_Pos, SOUND_HOOK_ATTACH_PLAYER, TeamMaskExceptSixup());
		}

		if(Events & COREEVENT_HOOK_ATTACH_GROUND)
			GameServer()->CreateSound(m_Pos, SOUND_HOOK_ATTACH_GROUND, TeamMaskExceptSelfAndSixup());

		if(Events & COREEVENT_HOOK_HIT_NOHOOK)
			GameServer()->CreateSound(m_Pos, SOUND_HOOK_NOATTACH, TeamMaskExceptSelfAndSixup());

		if(Events & COREEVENT_GROUND_JUMP)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_GROUND_JUMP;
		if(Events & COREEVENT_AIR_JUMP)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_AIR_JUMP;
		if(Events & COREEVENT_HOOK_ATTACH_PLAYER)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_HOOK_ATTACH_PLAYER;
		if(Events & COREEVENT_HOOK_ATTACH_GROUND)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_HOOK_ATTACH_GROUND;
		if(Events & COREEVENT_HOOK_HIT_NOHOOK)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_HOOK_HIT_NOHOOK;
	}

	if(m_pPlayer->GetTeam() == TEAM_SPECTATORS)
	{
		m_Pos.x = m_Input.m_TargetX;
		m_Pos.y = m_Input.m_TargetY;
	}

	// update the m_SendCore if needed
	{
		CNetObj_Character Predicted;
		CNetObj_Character Current;
		mem_zero(&Predicted, sizeof(Predicted));
		mem_zero(&Current, sizeof(Current));
		m_ReckoningCore.Write(&Predicted);
		m_Core.Write(&Current);

		// <FoxNet
		bool DDNetUpdate = m_Core.m_Reset || m_ReckoningTick + Server()->TickSpeed() * 3 < Server()->Tick() || mem_comp(&Predicted, &Current, sizeof(CNetObj_Character)) != 0;
		bool InstaUpdate = m_InSnake || m_Ufo.Active() || m_Spider.Active() || GetPlayer()->m_Spazzing || g_Config.m_SvInstantCoreUpdate;
		if(DDNetUpdate || InstaUpdate)
		{
			m_ReckoningTick = Server()->Tick();
			m_SendCore = m_Core;
			m_ReckoningCore = m_Core;
			m_Core.m_Reset = false;
		}
		// FoxNet>
	}
}

void CCharacter::TickPaused()
{
	++m_AttackTick;
	++m_DamageTakenTick;
	++m_Core.m_Ninja.m_ActivationTick;
	++m_ReckoningTick;
	if(m_LastAction != -1)
		++m_LastAction;
	if(m_Core.m_ActiveWeapon >= 0 && m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_AmmoRegenStart > -1)
		++m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_AmmoRegenStart;
	if(m_EmoteStop > -1)
		++m_EmoteStop;
}

bool CCharacter::IncreaseHealth(int Amount)
{
	if(m_Health >= 10)
		return false;
	m_Health = std::clamp(m_Health + Amount, 0, 10);
	return true;
}

bool CCharacter::IncreaseArmor(int Amount)
{
	if(m_Armor >= 10)
		return false;
	m_Armor = std::clamp(m_Armor + Amount, 0, 10);
	return true;
}

void CCharacter::StopRecording()
{
	// A team save removes the character while the database result is pending.
	// Keep the run demo until ProcessSaveTeam knows whether the save succeeded.
	if(g_Config.m_DcRecordsWebhookUrl[0] && GameServer()->m_pController->Teams().GetSaving(Team()))
		return;
	if(Server()->IsRecording(m_pPlayer->GetCid()))
	{
		CPlayerData *pData = GameServer()->Score()->PlayerData(m_pPlayer->GetCid());

		if(pData->m_RecordStopTick - Server()->Tick() <= Server()->TickSpeed() && pData->m_RecordStopTick != -1)
			Server()->SaveDemo(m_pPlayer->GetCid(), pData->m_RecordFinishTime, pData->m_pRecordRank, pData->m_RecordRankUnchanged, pData->m_RecordAccountUsername.c_str());
		else
			Server()->StopRecord(m_pPlayer->GetCid());

		pData->m_RecordStopTick = -1;
	}
}

void CCharacter::Die(int Killer, int Weapon, bool SendKillMsg)
{
	if(Killer != WEAPON_GAME && m_aSetSavePos[RESCUEMODE_AUTO])
		GetPlayer()->m_LastDeath = m_aRescueTee[RESCUEMODE_AUTO];
	StopRecording();
	int ModeSpecial = GameServer()->m_pController->OnCharacterDeath(this, GameServer()->m_apPlayers[Killer], Weapon);

	log_info("game", "kill killer='%d:%s' victim='%d:%s' weapon=%d special=%d",
		Killer, Server()->ClientName(Killer),
		m_pPlayer->GetCid(), Server()->ClientName(m_pPlayer->GetCid()), Weapon, ModeSpecial);

	if(SendKillMsg)
	{
		SendDeathMessageIfNotInLockedTeam(Killer, Weapon, ModeSpecial);
	}

	// a nice sound, and bursting tee death effect
	GameServer()->CreateSound(m_Pos, SOUND_PLAYER_DIE, TeamMask());
	// <FoxNet
	switch(GetPlayer()->Cosmetics()->m_DeathEffect)
	{
	case EDeathEffect::HammerHit:
	{
		GameServer()->CreateHammerHit(m_Pos, CosmeticMask(EItemType::Death));
		GameServer()->CreateSound(m_Pos, SOUND_HAMMER_FIRE, CosmeticMask(EItemType::Death));
		break;
	}
	case EDeathEffect::Explosion:
	{
		GameServer()->Explosion(m_Pos, CosmeticMask(EItemType::Death));
		GameServer()->CreateSound(m_Pos, SOUND_GRENADE_EXPLODE, CosmeticMask(EItemType::Death));
		break;
	}
	case EDeathEffect::Laser:
	{
		GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), CosmeticMask(EItemType::Death));
		new CLaserDeath(GameWorld(), GetPlayer()->GetCid(), m_Pos, CosmeticMask(EItemType::Death));
		break;
	}
	case EDeathEffect::DamageInd:
	{
		for(int i = 0; i < 8; i++)
			GameServer()->CreateDamageInd(m_Pos, 0.84f + (i * 0.76f), 1, CosmeticMask(EItemType::Death));
		break;
	}
	case EDeathEffect::Meteor:
	{
		GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), CosmeticMask(EItemType::Death));
		new CMeteor(GameWorld(), GetPlayer()->GetCid(), GetPos(), true);
		break;
	}
	default:
		GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), CosmeticMask(EItemType::Death));
		break;
	}
	// This only gets created if a player has cosmetics turned off
	GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), OppositeCosmeticMask(EItemType::Death));
	// FoxNet>

	// this is to rate limit respawning to 3 secs
	m_pPlayer->m_PreviousDieTick = m_pPlayer->m_DieTick;
	m_pPlayer->m_DieTick = Server()->Tick();

	m_Alive = false;
	SetSolo(false);

	GameServer()->m_World.RemoveEntity(this);
	GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = nullptr;
	Teams()->OnCharacterDeath(GetPlayer()->GetCid(), Weapon);
	CancelSwapRequests();

	// <FoxNet
	SetSpawnSolo(false);
	OnDie(Killer, Weapon, SendKillMsg);
	// FoxNet>
}

bool CCharacter::TakeDamage(vec2 Force, int Dmg, int From, int Weapon)
{
	if(Dmg)
	{
		SetEmote(EMOTE_PAIN, Server()->Tick() + 500 * Server()->TickSpeed() / 1000);
	}

	vec2 Temp = m_Core.m_Vel + Force;
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, Temp);

	return true;
}

void CCharacter::SendDeathMessageIfNotInLockedTeam(int Killer, int Weapon, int ModeSpecial)
{
	if((Team() == TEAM_FLOCK || Teams()->TeamFlock(Team()) || Teams()->TeamSize(Team()) == 1 || Teams()->GetTeamState(Team()) == ETeamState::OPEN || !Teams()->TeamLocked(Team())))
	{
		CNetMsg_Sv_KillMsg Msg;
		Msg.m_Killer = Killer;
		Msg.m_Victim = m_pPlayer->GetCid();
		Msg.m_Weapon = Weapon;
		Msg.m_ModeSpecial = ModeSpecial;
		Server()->SendPackMsg(&Msg, MSGFLAG_VITAL, -1);
	}
}

void CCharacter::CancelSwapRequests()
{
	for(auto &pPlayer : GameServer()->m_apPlayers)
	{
		if(pPlayer && pPlayer->m_SwapTargetsClientId == GetPlayer()->GetCid())
			pPlayer->m_SwapTargetsClientId = -1;
	}
	GetPlayer()->m_SwapTargetsClientId = -1;
}

void CCharacter::SnapCharacter(int SnappingClient, int MapId)
{
	int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	CCharacterCore *pCore;
	int Weapon = /*<FoxNet*/ GameServer()->GetWeaponType(m_Core.m_ActiveWeapon) /*FoxNet>*/,
	    AmmoCount = 0,
	    Health = 0,
	    Armor = 0;
	int Emote = DetermineEyeEmote();
	int Tick;
	if(!m_ReckoningTick || GameServer()->m_pController->IsGamePaused())
	{
		Tick = 0;
		pCore = &m_Core;
	}
	else
	{
		Tick = m_ReckoningTick;
		pCore = &m_SendCore;
	}

	// use ninja graphic for old clients if player is frozen
	if((m_Core.m_DeepFrozen || m_FreezeTime > 0) && SnappingClientVersion < VERSION_DDNET_NEW_HUD)
		Weapon = WEAPON_NINJA;

	// solo, collision, jetpack and ninjajetpack prediction
	if(m_pPlayer->GetCid() == SnappingClient)
	{
		int Faketuning = 0;
		if(m_pPlayer->GetClientVersion() < VERSION_DDNET_NEW_HUD)
		{
			if(m_Core.m_Jetpack && Weapon != WEAPON_NINJA)
				Faketuning |= FAKETUNE_JETPACK;
			if(m_Core.m_Solo)
				Faketuning |= FAKETUNE_SOLO;
			if(m_Core.m_HammerHitDisabled)
				Faketuning |= FAKETUNE_NOHAMMER;
			if(m_Core.m_CollisionDisabled)
				Faketuning |= FAKETUNE_NOCOLL;
			if(m_Core.m_HookHitDisabled)
				Faketuning |= FAKETUNE_NOHOOK;
			if(!m_Core.m_EndlessJump && m_Core.m_Jumps == 0)
				Faketuning |= FAKETUNE_NOJUMP;
			// <FoxNet
			if(m_Core.m_SpawnSolo)
				Faketuning |= FAKETUNE_SOLO;
			if(m_InSnake || m_Ufo.Active())
				Faketuning |= FAKETUNE_NOCOLL | FAKETUNE_NOHOOK | FAKETUNE_NOJUMP;
			if(m_Spider.Active())
				Faketuning |= FAKETUNE_NOJUMP;
			if(m_Core.m_Passive)
				Faketuning |= FAKETUNE_NOCOLL | FAKETUNE_NOHOOK | FAKETUNE_NOHAMMER;
			if(m_Core.m_Collidable)
				Faketuning |= FAKETUNE_NOCOLL;

			if(g_Config.m_SvTeeCursor)
				Faketuning |= FAKETUNE_NOCOLL | FAKETUNE_NOHOOK | FAKETUNE_NOHAMMER;

			if(MultiMapIdx() != m_pPlayer->MultiMapIdx() && !g_Config.m_SvMultimapAllowInteraction)
				Faketuning |= FAKETUNE_SOLO;

			if(!GetCurrentTuning()->m_PlayerHammering)
				Faketuning |= FAKETUNE_NOHAMMER;
			// FoxNet>
		}
		if(Faketuning != m_NeededFaketuning)
		{
			m_NeededFaketuning = Faketuning;
			GameServer()->SendTuningParams(m_pPlayer->GetCid(), GetOverriddenTuneZone()); // update tunings
		}
	}

	// use ninja graphic and set ammo count if player has ninjajetpack
	if(m_pPlayer->m_NinjaJetpack && m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN && !m_Core.m_DeepFrozen && m_FreezeTime == 0 && !m_Core.m_HasTelegunGun)
	{
		Weapon = WEAPON_NINJA;
		AmmoCount = 10;
	}

	if(m_pPlayer->GetCid() == SnappingClient || SnappingClient == SERVER_DEMO_CLIENT ||
		(!g_Config.m_SvStrictSpectateMode && m_pPlayer->GetCid() == GameServer()->m_apPlayers[SnappingClient]->SpectatorId()))
	{
		Health = m_Health;
		Armor = m_Armor;
		AmmoCount = (m_FreezeTime == 0 && m_Core.m_ActiveWeapon >= 0) ? m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo : 0;
	}
	for(CServerComponent *pComponent : GameServer()->m_vpComponents)
		pComponent->OnCharacterSnap(this, SnappingClient, Weapon, AmmoCount, Health, Armor, Emote, Tick);

	if(!Server()->IsSixup(SnappingClient))
	{
		CNetObj_Character Character = {};

		pCore->Write(&Character);

		// <FoxNet
		if(m_pPlayer->GetCid() != SnappingClient || GetPlayer()->IsPaused())
		{
			if(g_Config.m_SvTeeCursor)
			{
				Character.m_VelY = 0;
				Character.m_VelX = 0;
			}
			if(g_Config.m_SvTeeCursor || GetPlayer()->m_Spazzing)
			{
				Character.m_X = round_to_int(GetSpecialPos().x);
				Character.m_Y = round_to_int(GetSpecialPos().y);
			}
		}
		// FoxNet>

		Character.m_Tick = Tick;
		Character.m_Emote = Emote;

		if(!Server()->Translate(Character.m_HookedPlayer, SnappingClient))
			Character.m_HookedPlayer = -1;

		Character.m_AttackTick = SnapAttackTick(SnappingClient);
		Character.m_Direction = m_Input.m_Direction;
		Character.m_Weapon = Weapon;
		Character.m_AmmoCount = AmmoCount;
		Character.m_Health = Health;
		Character.m_Armor = Armor;
		Character.m_PlayerFlags = GetPlayer()->m_PlayerFlags;

		// <FoxNet
		if(m_Ufo.Active() && g_Config.m_SvUfoHideHookColl > 0)
		{
			if(g_Config.m_SvUfoHideHookColl == 1 || (g_Config.m_SvUfoHideHookColl == 2 && !m_Ufo.AllowHookColl()))
				Character.m_PlayerFlags &= ~PLAYERFLAG_AIM;
		}
		// FoxNet>

		Server()->SnapNewItem(MapId, Character);
	}
	else
	{
		protocol7::CNetObj_Character Character = {};

		pCore->Write(reinterpret_cast<CNetObj_CharacterCore *>(static_cast<protocol7::CNetObj_CharacterCore *>(&Character)));
		if(Character.m_Angle > (int)(pi * 256.0f))
		{
			Character.m_Angle -= (int)(2.0f * pi * 256.0f);
		}

		if(!Server()->Translate(Character.m_HookedPlayer, SnappingClient))
			Character.m_HookedPlayer = -1;

		// m_HookTick can be negative when using the hook_duration tune, which 0.7 clients
		// will consider invalid. https://github.com/ddnet/ddnet/issues/3915
		Character.m_HookTick = std::max(0, Character.m_HookTick);

		Character.m_Tick = Tick;
		Character.m_Emote = Emote;
		Character.m_AttackTick = SnapAttackTick(SnappingClient);
		Character.m_Direction = m_Input.m_Direction;
		Character.m_Weapon = Weapon;
		Character.m_AmmoCount = AmmoCount;

		if(m_FreezeTime > 0 || m_Core.m_DeepFrozen)
			Character.m_AmmoCount = m_Core.m_FreezeStart + g_Config.m_SvFreezeDelay * Server()->TickSpeed();
		else if(Weapon == WEAPON_NINJA)
			Character.m_AmmoCount = m_Core.m_Ninja.m_ActivationTick + g_pData->m_Weapons.m_Ninja.m_Duration * Server()->TickSpeed() / 1000;

		Character.m_Health = Health;
		Character.m_Armor = Armor;
		Character.m_TriggeredEvents = m_TriggeredEvents7;

		Server()->SnapNewItem(MapId, Character);
	}
}

bool CCharacter::CanSnapCharacter(int SnappingClient)
{
	if(SnappingClient == SERVER_DEMO_CLIENT)
		return true;

	CCharacter *pSnapChar = GameServer()->GetPlayerChar(SnappingClient);
	CPlayer *pSnapPlayer = GameServer()->m_apPlayers[SnappingClient];
	const auto CanCollideAfterSpawnSolo = [this](int ClientId) {
		CPlayer *pOtherPlayer = GameServer()->m_apPlayers[ClientId];
		return pOtherPlayer &&
		       (g_Config.m_SvMultimapAllowInteraction || pOtherPlayer->MultiMapIdx() == MultiMapIdx()) &&
		       Teams()->m_Core.CanCollideAfterSpawnSolo(GetPlayer()->GetCid(), ClientId);
	};

	// Keep characters visible while temporary solo prevents a collision that
	// would become possible as soon as SpawnSolo expires.
	if(pSnapPlayer->GetTeam() == TEAM_SPECTATORS || pSnapPlayer->IsPaused())
	{
		if(pSnapPlayer->SpectatorId() >= 0)
		{
			CCharacter *pSpecChar = GameServer()->GetPlayerChar(pSnapPlayer->SpectatorId());
			if(pSpecChar && (m_Core.m_SpawnSolo || pSpecChar->Core()->m_SpawnSolo) &&
				CanCollideAfterSpawnSolo(pSnapPlayer->SpectatorId()))
				return true;
		}
	}
	else if(pSnapChar && (m_Core.m_SpawnSolo || pSnapChar->Core()->m_SpawnSolo) &&
		CanCollideAfterSpawnSolo(SnappingClient))
		return true;

	if(pSnapPlayer->GetTeam() == TEAM_SPECTATORS || pSnapPlayer->IsPaused())
	{
		if(pSnapPlayer->SpectatorId() != SPEC_FREEVIEW && !CanCollide(pSnapPlayer->SpectatorId()) && (pSnapPlayer->GetShowOthers() == SHOW_OTHERS_OFF || (pSnapPlayer->GetShowOthers() == SHOW_OTHERS_ONLY_TEAM && !SameTeam(pSnapPlayer->SpectatorId()))))
			return false;
		else if(pSnapPlayer->SpectatorId() == SPEC_FREEVIEW && !CanCollide(SnappingClient) && pSnapPlayer->m_SpecTeam && !SameTeam(SnappingClient))
			return false;
	}
	else if(pSnapChar && !pSnapChar->m_Core.m_Super && !CanCollide(SnappingClient) && (pSnapPlayer->GetShowOthers() == SHOW_OTHERS_OFF || (pSnapPlayer->GetShowOthers() == SHOW_OTHERS_ONLY_TEAM && !SameTeam(SnappingClient))))
		return false;

	return true;
}

bool CCharacter::IsSnappingCharacterInView(int SnappingClientId)
{
	// A player may not be clipped away if their hook or a hook attached to them is in the field of view
	bool PlayerAndHookNotInView = NetworkClippedLine(SnappingClientId, m_Pos, m_Core.m_HookPos);
	bool AttachedHookInView = false;
	if(PlayerAndHookNotInView)
	{
		for(const auto &AttachedPlayerId : m_Core.m_AttachedPlayers)
		{
			const CCharacter *pOtherPlayer = GameServer()->GetPlayerChar(AttachedPlayerId);
			if(pOtherPlayer && pOtherPlayer->m_Core.HookedPlayer() == m_pPlayer->GetCid())
			{
				if(!NetworkClippedLine(SnappingClientId, m_Pos, pOtherPlayer->m_Pos))
				{
					AttachedHookInView = true;
					break;
				}
			}
		}
	}
	if(PlayerAndHookNotInView && !AttachedHookInView)
	{
		return false;
	}
	return true;
}

void CCharacter::Snap(int SnappingClient)
{
	if(!CanSnapCharacter(SnappingClient))
		return;

	// always snap the snapping client, even if it is not in view
	if(!IsSnappingCharacterInView(SnappingClient) && m_pPlayer->GetCid() != SnappingClient)
		return;

	// <FoxNet
	if(GetPlayer()->m_Invisible && SnappingClient != m_pPlayer->GetCid() && SnappingClient >= 0 && !Server()->ClientSlotEmpty(SnappingClient))
		if(!GameServer()->m_apPlayers[SnappingClient]->m_Invisible && Server()->GetAuthedState(SnappingClient) < AUTHED_MOD)
			return;

	for(CServerComponent *pComponent : GameServer()->m_vpComponents)
	{
		if(!pComponent->CanSnapCharacter(this, SnappingClient))
			return;
	}

	// Multimap
	{
		CPlayer *pSnapPlayer = (SnappingClient >= 0 && SnappingClient < Server()->MaxClients()) ? GameServer()->m_apPlayers[SnappingClient] : nullptr;

		if(pSnapPlayer)
		{
			if(MultiMapIdx() != pSnapPlayer->MultiMapIdx() && !g_Config.m_SvMultimapShowOthers && !g_Config.m_SvMultimapAllowInteraction)
				return;
		}
	}
	// FoxNet>

	int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);

	// Translate id, if we are not in the map of the other person display us as weapon and our hook as a laser.
	// This shouldn't happen but is realistically impossible to avoid as soon as you zoom out a little or simply
	// more than 62 tees are around you. A bug might also occur in the playermapping algorithm, so best practice is to never let
	// a player be confused by why they got hooked or why some projectiles randomly appear by showing the player as weapon.
	int TranslatedId = m_pPlayer->GetCid();
	if(SnappingClient > -1 && !Server()->Translate(TranslatedId, SnappingClient))
	{
		CSnapContext SnapContext = CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient);

		int Subtype = GetActiveWeapon();
		int Type = Subtype == WEAPON_NINJA ? POWERUP_NINJA : POWERUP_WEAPON;
		if(m_aUntranslatedId[EUntranslatedMap::ID_WEAPON])
			GameServer()->SnapPickup(SnapContext, *m_aUntranslatedId[EUntranslatedMap::ID_WEAPON], m_Pos, Type, Subtype, 0, PICKUPFLAG_NO_PREDICT);

		if(m_Core.m_HookState != HOOK_IDLE && m_Core.m_HookState != HOOK_RETRACTED && m_aUntranslatedId[EUntranslatedMap::ID_HOOK])
		{
			int StartTick = Server()->Tick() - 3;
			GameServer()->SnapLaserObject(SnapContext, *m_aUntranslatedId[EUntranslatedMap::ID_HOOK], m_Core.m_HookPos, m_Pos, StartTick, -1, LASERTYPE_RIFLE);
		}
		return;
	}

	// otherwise show our normal tee and send ddnet character stuff
	SnapCharacter(SnappingClient, TranslatedId);

	CNetObj_DDNetCharacter DDNetCharacter = {};
	DDNetCharacter.m_Flags = 0;
	if(m_Core.m_Solo)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SOLO;
	if(m_Core.m_Super)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SUPER;
	if(m_Core.m_Invincible)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_INVINCIBLE;
	if(m_Core.m_EndlessHook)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_ENDLESS_HOOK;
	if(m_Core.m_CollisionDisabled || !GetCurrentTuning()->m_PlayerCollision)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_COLLISION_DISABLED;
	if(m_Core.m_HookHitDisabled || !GetCurrentTuning()->m_PlayerHooking)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_HOOK_HIT_DISABLED;
	if(m_Core.m_EndlessJump)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_ENDLESS_JUMP;
	if(m_Core.m_Jetpack)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_JETPACK;
	if(m_Core.m_HammerHitDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_HAMMER_HIT_DISABLED;
	if(m_Core.m_ShotgunHitDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SHOTGUN_HIT_DISABLED;
	if(m_Core.m_GrenadeHitDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_GRENADE_HIT_DISABLED;
	if(m_Core.m_LaserHitDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_LASER_HIT_DISABLED;
	if(m_Core.m_HasTelegunGun)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_TELEGUN_GUN;
	if(m_Core.m_HasTelegunGrenade)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_TELEGUN_GRENADE;
	if(m_Core.m_HasTelegunLaser)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_TELEGUN_LASER;
	if(m_Core.m_LiveFrozen)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_MOVEMENTS_DISABLED;

	DDNetCharacter.m_FreezeEnd = m_Core.m_DeepFrozen ? -1 : (m_FreezeTime == 0 ? 0 : Server()->Tick() + m_FreezeTime);

	DDNetCharacter.m_Jumps = m_Core.m_Jumps;
	DDNetCharacter.m_TeleCheckpoint = m_TeleCheckpoint;

	int StrongWeakId = m_StrongWeakId;
	if(!Server()->ClientSupportsServerMaxClients(SnappingClient) && SnappingClient >= 0 && GameServer()->m_apPlayers[SnappingClient])
		StrongWeakId = GameServer()->m_apPlayers[SnappingClient]->m_aStrongWeakId[TranslatedId];
	DDNetCharacter.m_StrongWeakId = StrongWeakId;

	// Display Information
	DDNetCharacter.m_JumpedTotal = m_Core.m_JumpedTotal;
	DDNetCharacter.m_NinjaActivationTick = m_Core.m_Ninja.m_ActivationTick;
	// <FoxNet
	// A custom weapon snapped as the ninja never runs out. An activation tick ahead of now is what
	// stops the client predicting a timeout for it, and tells its hud there is no duration to draw.
	for(int Weapon = NUM_WEAPONS; Weapon < NUM_EXTRA_WEAPONS; Weapon++)
	{
		if(!GetWeaponGot(Weapon) || GameServer()->GetWeaponType(Weapon) != WEAPON_NINJA)
			continue;

		DDNetCharacter.m_NinjaActivationTick = Server()->Tick() + g_pData->m_Weapons.m_Ninja.m_Duration * Server()->TickSpeed() / 1000;
		break;
	}
	// FoxNet>
	DDNetCharacter.m_FreezeStart = m_Core.m_FreezeStart;
	if(m_Core.m_IsInFreeze)
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_IN_FREEZE;
	}
	if(Teams()->IsPractice(Team()))
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_PRACTICE_MODE;
	}
	if(Teams()->TeamLocked(Team()))
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_LOCK_MODE;
	}
	if(Teams()->TeamFlock(Team()))
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_TEAM0_MODE;
	}
	DDNetCharacter.m_TargetX = m_Core.m_Input.m_TargetX;
	DDNetCharacter.m_TargetY = m_Core.m_Input.m_TargetY;

	// OVERRIDE_NONE is the default value, the object is zeroed, so it would incorrectly become 0
	DDNetCharacter.m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;

	// <FoxNet
	if(m_Core.m_SpawnSolo)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SOLO;

	DDNetCharacter.m_TuneZoneOverride = m_TuneZoneOverride;
	CPlayer *SnapPlayer = (SnappingClient >= 0 && SnappingClient < Server()->MaxClients()) ? GameServer()->m_apPlayers[SnappingClient] : nullptr;

	if(SnapPlayer)
	{
		if(MultiMapIdx() != SnapPlayer->MultiMapIdx() && g_Config.m_SvMultimapShowOthers && !g_Config.m_SvMultimapAllowInteraction)
			DDNetCharacter.m_Flags |= CHARACTERFLAG_SOLO;

		m_Ufo.Snap(SnappingClient);
		m_Spider.Snap(SnappingClient);

		if(SnapPlayer->ShowsCosmetic(EItemType::Effect, m_pPlayer->GetCid()))
		{
			if(GetPlayer()->Cosmetics()->m_Sparkle)
				DDNetCharacter.m_Flags |= CHARACTERFLAG_INVINCIBLE;

			if(GetPlayer()->Cosmetics()->m_InverseAim && !Server()->ClientSlotEmpty(SnappingClient) && Server()->GetAuthedState(SnappingClient) < AUTHED_MOD)
			{
				DDNetCharacter.m_TargetX = GetSnappedTargetPos(SnappingClient).x;
				DDNetCharacter.m_TargetY = GetSnappedTargetPos(SnappingClient).y;
			}
		}
	}

	CCharacter *pSnapChar = GameServer()->GetPlayerChar(SnappingClient);

	const auto WeaponFlag = [](int Weapon) {
		switch(Weapon)
		{
		case WEAPON_HAMMER: return (int)CHARACTERFLAG_WEAPON_HAMMER;
		case WEAPON_GUN: return (int)CHARACTERFLAG_WEAPON_GUN;
		case WEAPON_SHOTGUN: return (int)CHARACTERFLAG_WEAPON_SHOTGUN;
		case WEAPON_GRENADE: return (int)CHARACTERFLAG_WEAPON_GRENADE;
		case WEAPON_LASER: return (int)CHARACTERFLAG_WEAPON_LASER;
		case WEAPON_NINJA: return (int)CHARACTERFLAG_WEAPON_NINJA;
		default: return 0;
		}
	};

	for(int Weapon = WEAPON_HAMMER; Weapon < NUM_EXTRA_WEAPONS; Weapon++)
		if(GetWeaponGot(Weapon))
			DDNetCharacter.m_Flags |= WeaponFlag(GameServer()->GetWeaponType(Weapon));

	if(pSnapChar)
	{
		if(m_InSnake || m_Ufo.Active())
		{
			DDNetCharacter.m_Jumps = 0;
			DDNetCharacter.m_JumpedTotal = 0;
			if(m_InSnake)
			{
				if(pSnapChar->m_InSnake)
					DDNetCharacter.m_Flags |= CHARACTERFLAG_COLLISION_DISABLED;
				DDNetCharacter.m_Flags &= ~CHARACTERFLAG_INVINCIBLE;
			}
			if(m_Ufo.Active() && SnappingClient == GetPlayer()->GetCid())
				DDNetCharacter.m_Flags |= CHARACTERFLAG_MOVEMENTS_DISABLED;
		}
		if(m_Spider.Active() && SnappingClient == GetPlayer()->GetCid())
			DDNetCharacter.m_Flags |= CHARACTERFLAG_MOVEMENTS_DISABLED;

		if(pSnapChar->Core()->m_Passive)
			DDNetCharacter.m_Flags |= CHARACTERFLAG_HOOK_HIT_DISABLED | CHARACTERFLAG_HAMMER_HIT_DISABLED;
		if(!pSnapChar->Core()->m_Hittable && m_pPlayer->GetCid() != SnappingClient)
			DDNetCharacter.m_Flags |= CHARACTERFLAG_HAMMER_HIT_DISABLED;
		if(!pSnapChar->Core()->m_Hookable && m_pPlayer->GetCid() != SnappingClient)
			DDNetCharacter.m_Flags |= CHARACTERFLAG_HOOK_HIT_DISABLED;
	}
	if(m_Core.m_Passive || g_Config.m_SvTeeCursor)
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_COLLISION_DISABLED;
		DDNetCharacter.m_Flags |= CHARACTERFLAG_HOOK_HIT_DISABLED;
		DDNetCharacter.m_Flags |= CHARACTERFLAG_HAMMER_HIT_DISABLED;
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SHOTGUN_HIT_DISABLED;
		DDNetCharacter.m_Flags |= CHARACTERFLAG_GRENADE_HIT_DISABLED;
		DDNetCharacter.m_Flags |= CHARACTERFLAG_LASER_HIT_DISABLED;
	}
	if(!m_Core.m_Collidable && m_pPlayer->GetCid() == SnappingClient)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_COLLISION_DISABLED;
	if(!GetCurrentTuning()->m_PlayerHammering)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_HAMMER_HIT_DISABLED;
	// FoxNet>

	Server()->SnapNewItem(TranslatedId, DDNetCharacter);
}

void CCharacter::PostGlobalSnap()
{
	m_TriggeredEvents7 = 0;
}

// DDRace

bool CCharacter::CanCollide(int ClientId)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer)
		return false;
	if(pPlayer->MultiMapIdx() != MultiMapIdx() && !g_Config.m_SvMultimapAllowInteraction)
		return false;

	return Teams()->m_Core.CanCollide(GetPlayer()->GetCid(), ClientId);
}
bool CCharacter::SameTeam(int ClientId)
{
	return Teams()->m_Core.SameTeam(GetPlayer()->GetCid(), ClientId);
}

int CCharacter::Team()
{
	return Teams()->m_Core.Team(m_pPlayer->GetCid());
}

void CCharacter::FillAntibot(CAntibotCharacterData *pData)
{
	pData->m_Pos = m_Pos;
	pData->m_Vel = m_Core.m_Vel;
	pData->m_Angle = m_Core.m_Angle;
	pData->m_HookedPlayer = m_Core.HookedPlayer();
	pData->m_SpawnTick = m_SpawnTick;
	pData->m_WeaponChangeTick = m_WeaponChangeTick;

	// 0
	pData->m_aLatestInputs[0].m_Direction = m_LatestInput.m_Direction;
	pData->m_aLatestInputs[0].m_TargetX = m_LatestInput.m_TargetX;
	pData->m_aLatestInputs[0].m_TargetY = m_LatestInput.m_TargetY;
	pData->m_aLatestInputs[0].m_Jump = m_LatestInput.m_Jump;
	pData->m_aLatestInputs[0].m_Fire = m_LatestInput.m_Fire;
	pData->m_aLatestInputs[0].m_Hook = m_LatestInput.m_Hook;
	pData->m_aLatestInputs[0].m_PlayerFlags = m_LatestInput.m_PlayerFlags;
	pData->m_aLatestInputs[0].m_WantedWeapon = m_LatestInput.m_WantedWeapon;
	pData->m_aLatestInputs[0].m_NextWeapon = m_LatestInput.m_NextWeapon;
	pData->m_aLatestInputs[0].m_PrevWeapon = m_LatestInput.m_PrevWeapon;

	// 1
	pData->m_aLatestInputs[1].m_Direction = m_LatestPrevInput.m_Direction;
	pData->m_aLatestInputs[1].m_TargetX = m_LatestPrevInput.m_TargetX;
	pData->m_aLatestInputs[1].m_TargetY = m_LatestPrevInput.m_TargetY;
	pData->m_aLatestInputs[1].m_Jump = m_LatestPrevInput.m_Jump;
	pData->m_aLatestInputs[1].m_Fire = m_LatestPrevInput.m_Fire;
	pData->m_aLatestInputs[1].m_Hook = m_LatestPrevInput.m_Hook;
	pData->m_aLatestInputs[1].m_PlayerFlags = m_LatestPrevInput.m_PlayerFlags;
	pData->m_aLatestInputs[1].m_WantedWeapon = m_LatestPrevInput.m_WantedWeapon;
	pData->m_aLatestInputs[1].m_NextWeapon = m_LatestPrevInput.m_NextWeapon;
	pData->m_aLatestInputs[1].m_PrevWeapon = m_LatestPrevInput.m_PrevWeapon;

	// 2
	pData->m_aLatestInputs[2].m_Direction = m_LatestPrevPrevInput.m_Direction;
	pData->m_aLatestInputs[2].m_TargetX = m_LatestPrevPrevInput.m_TargetX;
	pData->m_aLatestInputs[2].m_TargetY = m_LatestPrevPrevInput.m_TargetY;
	pData->m_aLatestInputs[2].m_Jump = m_LatestPrevPrevInput.m_Jump;
	pData->m_aLatestInputs[2].m_Fire = m_LatestPrevPrevInput.m_Fire;
	pData->m_aLatestInputs[2].m_Hook = m_LatestPrevPrevInput.m_Hook;
	pData->m_aLatestInputs[2].m_PlayerFlags = m_LatestPrevPrevInput.m_PlayerFlags;
	pData->m_aLatestInputs[2].m_WantedWeapon = m_LatestPrevPrevInput.m_WantedWeapon;
	pData->m_aLatestInputs[2].m_NextWeapon = m_LatestPrevPrevInput.m_NextWeapon;
	pData->m_aLatestInputs[2].m_PrevWeapon = m_LatestPrevPrevInput.m_PrevWeapon;
}

void CCharacter::HandleBroadcast()
{
	CPlayerData *pData = GameServer()->Score()->PlayerData(m_pPlayer->GetCid());

	if(m_DDRaceState == ERaceState::STARTED && m_pPlayer->GetClientVersion() == VERSION_VANILLA && !Server()->IsSixup(m_pPlayer->GetCid()) &&
		m_LastTimeCpBroadcasted != m_LastTimeCp && m_LastTimeCp > -1 &&
		m_TimeCpBroadcastEndTick > Server()->Tick() && pData->m_BestTime && pData->m_aBestTimeCp[m_LastTimeCp] != 0)
	{
		char aBroadcast[128];
		float Diff = m_aCurrentTimeCp[m_LastTimeCp] - pData->m_aBestTimeCp[m_LastTimeCp];
		str_format(aBroadcast, sizeof(aBroadcast), "Checkpoint | Diff : %+5.2f", Diff);
		GameServer()->SendBroadcast(aBroadcast, m_pPlayer->GetCid());
		m_LastTimeCpBroadcasted = m_LastTimeCp;
		m_LastBroadcast = Server()->Tick();
	}
	else if((m_pPlayer->m_TimerType == CPlayer::TIMERTYPE_BROADCAST || m_pPlayer->m_TimerType == CPlayer::TIMERTYPE_GAMETIMER_AND_BROADCAST) && m_DDRaceState == ERaceState::STARTED && m_LastBroadcast + Server()->TickSpeed() * g_Config.m_SvTimeInBroadcastInterval <= Server()->Tick())
	{
		char aBuf[32];
		int Time = (int64_t)100 * ((float)(Server()->Tick() - m_StartTime) / ((float)Server()->TickSpeed()));
		str_time(Time, ETimeFormat::HOURS, aBuf, sizeof(aBuf));
		GameServer()->SendBroadcast(aBuf, m_pPlayer->GetCid(), false);
		m_LastTimeCpBroadcasted = m_LastTimeCp;
		m_LastBroadcast = Server()->Tick();
	}
}

void CCharacter::HandleSkippableTiles(int Index)
{
	// handle death-tiles and leaving gamelayer
	if((Collision()->GetCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetFrontCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetFrontCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetFrontCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetFrontCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH) &&
		!m_Core.m_Super && !m_Core.m_Invincible && !(Team() && Teams()->TeeFinished(m_pPlayer->GetCid())))
	{
		if(Teams()->IsPractice(Team()))
		{
			Freeze();
			// Rate limit death effects to once per second
			if(Server()->Tick() - m_pPlayer->m_DieTick >= Server()->TickSpeed())
			{
				m_pPlayer->m_DieTick = Server()->Tick();
				GameServer()->CreateSound(m_Pos, SOUND_PLAYER_DIE, TeamMask());
				GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), TeamMask());
			}
		}
		else
		{
			Die(m_pPlayer->GetCid(), WEAPON_WORLD);
			return;
		}
	}

	// <FoxNet
	if(GetPlayer()->m_IgnoreGamelayer)
		;
	else if(GameLayerClipped(m_Pos))
	{
		Die(m_pPlayer->GetCid(), WEAPON_WORLD);
		return;
	}

	if(Index < 0)
		return;

	// handle speedup tiles
	if(Collision()->IsSpeedup(Index))
	{
		vec2 Direction, TempVel = m_Core.m_Vel;
		int Force, Type, MaxSpeed = 0;
		Collision()->GetSpeedup(Index, &Direction, &Force, &MaxSpeed, &Type);

		if(Type == TILE_SPEED_BOOST_OLD)
		{
			float TeeAngle, SpeederAngle, DiffAngle, SpeedLeft, TeeSpeed;
			if(Force == 255 && MaxSpeed)
			{
				m_Core.m_Vel = Direction * (MaxSpeed / 5);
			}
			else
			{
				if(MaxSpeed > 0 && MaxSpeed < 5)
					MaxSpeed = 5;
				if(MaxSpeed > 0)
				{
					if(Direction.x > 0.0000001f)
						SpeederAngle = -std::atan(Direction.y / Direction.x);
					else if(Direction.x < 0.0000001f)
						SpeederAngle = std::atan(Direction.y / Direction.x) + 2.0f * std::asin(1.0f);
					else if(Direction.y > 0.0000001f)
						SpeederAngle = std::asin(1.0f);
					else
						SpeederAngle = std::asin(-1.0f);

					if(SpeederAngle < 0)
						SpeederAngle = 4.0f * std::asin(1.0f) + SpeederAngle;

					if(TempVel.x > 0.0000001f)
						TeeAngle = -std::atan(TempVel.y / TempVel.x);
					else if(TempVel.x < 0.0000001f)
						TeeAngle = std::atan(TempVel.y / TempVel.x) + 2.0f * std::asin(1.0f);
					else if(TempVel.y > 0.0000001f)
						TeeAngle = std::asin(1.0f);
					else
						TeeAngle = std::asin(-1.0f);

					if(TeeAngle < 0)
						TeeAngle = 4.0f * std::asin(1.0f) + TeeAngle;

					TeeSpeed = std::sqrt(std::pow(TempVel.x, 2) + std::pow(TempVel.y, 2));

					DiffAngle = SpeederAngle - TeeAngle;
					SpeedLeft = MaxSpeed / 5.0f - std::cos(DiffAngle) * TeeSpeed;
					// A tee at rest takes its angle from atan(0/0), leaving SpeedLeft NaN, which
					// converts to INT_MIN. That has no absolute value, so it does not exceed.
					const int SpeedLeftInt = round_truncate(SpeedLeft);
					const bool Exceeds = SpeedLeftInt != std::numeric_limits<int>::min() && absolute(SpeedLeftInt) > Force;
					if(Exceeds && SpeedLeft > 0.0000001f)
						TempVel += Direction * Force;
					else if(Exceeds)
						TempVel += Direction * -Force;
					else
						TempVel += Direction * SpeedLeft;
				}
				else
					TempVel += Direction * Force;

				m_Core.m_Vel = ClampVel(m_MoveRestrictions, TempVel);
			}
		}
		else if(Type == TILE_SPEED_BOOST)
		{
			constexpr float MaxSpeedScale = 5.0f;
			if(MaxSpeed == 0)
			{
				float MaxRampSpeed = GetCurrentTuning()->m_VelrampRange / (50 * log(std::max((float)GetCurrentTuning()->m_VelrampCurvature, 1.01f)));
				MaxSpeed = std::max(MaxRampSpeed, GetCurrentTuning()->m_VelrampStart / 50) * MaxSpeedScale;
			}

			// (signed) length of projection
			float CurrentDirectionalSpeed = dot(Direction, m_Core.m_Vel);
			float TempMaxSpeed = MaxSpeed / MaxSpeedScale;
			if(CurrentDirectionalSpeed + Force > TempMaxSpeed)
				TempVel += Direction * (TempMaxSpeed - CurrentDirectionalSpeed);
			else
				TempVel += Direction * Force;

			m_Core.m_Vel = ClampVel(m_MoveRestrictions, TempVel);
		}
	}
}

bool CCharacter::IsSwitchActiveCb(unsigned char Number, void *pUser)
{
	CCharacter *pThis = (CCharacter *)pUser;
	auto &aSwitchers = pThis->Switchers();
	return !aSwitchers.empty() && pThis->Team() != TEAM_SUPER && aSwitchers[Number].m_aStatus[pThis->Team()];
}

void CCharacter::SetTimeCheckpoint(int TimeCheckpoint)
{
	if(TimeCheckpoint > -1 && m_DDRaceState == ERaceState::STARTED && m_aCurrentTimeCp[TimeCheckpoint] == 0.0f && m_Time != 0.0f)
	{
		m_LastTimeCp = TimeCheckpoint;
		m_aCurrentTimeCp[m_LastTimeCp] = m_Time;
		m_TimeCpBroadcastEndTick = Server()->Tick() + Server()->TickSpeed() * 2;
		if(m_pPlayer->GetClientVersion() >= VERSION_DDRACE || Server()->IsSixup(m_pPlayer->GetCid()))
		{
			CPlayerData *pData = GameServer()->Score()->PlayerData(m_pPlayer->GetCid());
			if(pData->m_aBestTimeCp[m_LastTimeCp] != 0.0f)
			{
				if(Server()->IsSixup(m_pPlayer->GetCid()))
				{
					protocol7::CNetMsg_Sv_Checkpoint Msg;
					Msg.m_Diff = static_cast<int>(time_milliseconds_from_seconds(m_aCurrentTimeCp[m_LastTimeCp]) - time_milliseconds_from_seconds(pData->m_aBestTimeCp[m_LastTimeCp]));
					Server()->SendPackMsg(&Msg, MSGFLAG_VITAL, m_pPlayer->GetCid());
				}
				else
				{
					CNetMsg_Sv_DDRaceTime Msg;
					Msg.m_Time = static_cast<int>(time_even_centiseconds_from_seconds(m_Time));
					Msg.m_Finish = 0;
					Msg.m_Check = static_cast<int>(time_even_centiseconds_from_seconds(m_aCurrentTimeCp[m_LastTimeCp]) - time_even_centiseconds_from_seconds(pData->m_aBestTimeCp[m_LastTimeCp]));
					Server()->SendPackMsg(&Msg, MSGFLAG_VITAL, m_pPlayer->GetCid());
				}
			}
		}
	}
}

void CCharacter::HandleTiles(int Index)
{
	int MapIndex = Index;
	// int PureMapIndex = Collision()->GetPureMapIndex(m_Pos);
	m_LastTileIndex = m_TileIndex;
	m_LastTileFIndex = m_TileFIndex;
	m_TileIndex = Collision()->GetTileIndex(MapIndex);
	m_TileFIndex = Collision()->GetFrontTileIndex(MapIndex);
	m_MoveRestrictions = Collision()->GetMoveRestrictions(IsSwitchActiveCb, this, m_Pos, 18.0f, MapIndex);
	if(Index < 0)
	{
		m_LastRefillJumps = false;
		m_LastPenalty = false;
		m_LastBonus = false;
		return;
	}
	SetTimeCheckpoint(Collision()->IsTimeCheckpoint(MapIndex));
	SetTimeCheckpoint(Collision()->IsFrontTimeCheckpoint(MapIndex));
	int TeleCheckpoint = Collision()->IsTeleCheckpoint(MapIndex);
	if(TeleCheckpoint)
		m_TeleCheckpoint = TeleCheckpoint;

	GameServer()->m_pController->HandleCharacterTiles(this, Index);
	if(!m_Alive)
		return;

	// freeze
	if(((m_TileIndex == TILE_FREEZE) || (m_TileFIndex == TILE_FREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible && !m_Core.m_DeepFrozen)
	{
		Freeze();
	}
	else if(((m_TileIndex == TILE_UNFREEZE) || (m_TileFIndex == TILE_UNFREEZE)) && !m_Core.m_DeepFrozen)
	{
		if(Unfreeze())
			GameServer()->m_Quests.OnUnfreezeTile(GetPlayer()->GetCid()); // FoxNet
	}

	// deep freeze
	if(((m_TileIndex == TILE_DFREEZE) || (m_TileFIndex == TILE_DFREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible && !m_Core.m_DeepFrozen)
		m_Core.m_DeepFrozen = true;
	else if(((m_TileIndex == TILE_DUNFREEZE) || (m_TileFIndex == TILE_DUNFREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible && m_Core.m_DeepFrozen)
		m_Core.m_DeepFrozen = false;

	// live freeze
	if(((m_TileIndex == TILE_LFREEZE) || (m_TileFIndex == TILE_LFREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		m_Core.m_LiveFrozen = true;
	}
	else if(((m_TileIndex == TILE_LUNFREEZE) || (m_TileFIndex == TILE_LUNFREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		m_Core.m_LiveFrozen = false;
	}

	// endless hook
	if(((m_TileIndex == TILE_EHOOK_ENABLE) || (m_TileFIndex == TILE_EHOOK_ENABLE)))
	{
		SetEndlessHook(true);
	}
	else if(((m_TileIndex == TILE_EHOOK_DISABLE) || (m_TileFIndex == TILE_EHOOK_DISABLE)))
	{
		SetEndlessHook(false);
	}

	// hit others
	if(((m_TileIndex == TILE_HIT_DISABLE) || (m_TileFIndex == TILE_HIT_DISABLE)) && (!m_Core.m_HammerHitDisabled || !m_Core.m_ShotgunHitDisabled || !m_Core.m_GrenadeHitDisabled || !m_Core.m_LaserHitDisabled))
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't hit others");
		m_Core.m_HammerHitDisabled = true;
		m_Core.m_ShotgunHitDisabled = true;
		m_Core.m_GrenadeHitDisabled = true;
		m_Core.m_LaserHitDisabled = true;
	}
	else if(((m_TileIndex == TILE_HIT_ENABLE) || (m_TileFIndex == TILE_HIT_ENABLE)) && (m_Core.m_HammerHitDisabled || m_Core.m_ShotgunHitDisabled || m_Core.m_GrenadeHitDisabled || m_Core.m_LaserHitDisabled))
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can hit others");
		m_Core.m_ShotgunHitDisabled = false;
		m_Core.m_GrenadeHitDisabled = false;
		m_Core.m_HammerHitDisabled = false;
		m_Core.m_LaserHitDisabled = false;
	}

	// collide with others
	if(((m_TileIndex == TILE_NPC_DISABLE) || (m_TileFIndex == TILE_NPC_DISABLE)) && !m_Core.m_CollisionDisabled)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't collide with others");
		m_Core.m_CollisionDisabled = true;
	}
	else if(((m_TileIndex == TILE_NPC_ENABLE) || (m_TileFIndex == TILE_NPC_ENABLE)) && m_Core.m_CollisionDisabled)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can collide with others");
		m_Core.m_CollisionDisabled = false;
	}

	// hook others
	if(((m_TileIndex == TILE_NPH_DISABLE) || (m_TileFIndex == TILE_NPH_DISABLE)) && !m_Core.m_HookHitDisabled)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't hook others");
		m_Core.m_HookHitDisabled = true;
	}
	else if(((m_TileIndex == TILE_NPH_ENABLE) || (m_TileFIndex == TILE_NPH_ENABLE)) && m_Core.m_HookHitDisabled)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can hook others");
		m_Core.m_HookHitDisabled = false;
	}

	// unlimited air jumps
	if(((m_TileIndex == TILE_UNLIMITED_JUMPS_ENABLE) || (m_TileFIndex == TILE_UNLIMITED_JUMPS_ENABLE)) && !m_Core.m_EndlessJump)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You have unlimited air jumps");
		m_Core.m_EndlessJump = true;
	}
	else if(((m_TileIndex == TILE_UNLIMITED_JUMPS_DISABLE) || (m_TileFIndex == TILE_UNLIMITED_JUMPS_DISABLE)) && m_Core.m_EndlessJump)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You don't have unlimited air jumps");
		m_Core.m_EndlessJump = false;
	}

	// walljump
	if((m_TileIndex == TILE_WALLJUMP) || (m_TileFIndex == TILE_WALLJUMP))
	{
		if(m_Core.m_Vel.y > 0 && m_Core.m_Colliding && m_Core.m_LeftWall)
		{
			m_Core.m_LeftWall = false;
			m_Core.m_JumpedTotal = m_Core.m_Jumps >= 2 ? m_Core.m_Jumps - 2 : 0;
			m_Core.m_Jumped = 1;
		}
	}

	// jetpack gun
	if(((m_TileIndex == TILE_JETPACK_ENABLE) || (m_TileFIndex == TILE_JETPACK_ENABLE)) && !m_Core.m_Jetpack)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You have a jetpack gun");
		m_Core.m_Jetpack = true;
	}
	else if(((m_TileIndex == TILE_JETPACK_DISABLE) || (m_TileFIndex == TILE_JETPACK_DISABLE)) && m_Core.m_Jetpack)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You lost your jetpack gun");
		m_Core.m_Jetpack = false;
	}

	// refill jumps
	if(((m_TileIndex == TILE_REFILL_JUMPS) || (m_TileFIndex == TILE_REFILL_JUMPS)) && !m_LastRefillJumps)
	{
		m_Core.m_JumpedTotal = 0;
		m_Core.m_Jumped = 0;
		m_LastRefillJumps = true;
	}
	if((m_TileIndex != TILE_REFILL_JUMPS) && (m_TileFIndex != TILE_REFILL_JUMPS))
	{
		m_LastRefillJumps = false;
	}

	// Teleport gun
	if(((m_TileIndex == TILE_TELE_GUN_ENABLE) || (m_TileFIndex == TILE_TELE_GUN_ENABLE)) && !m_Core.m_HasTelegunGun)
	{
		m_Core.m_HasTelegunGun = true;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport gun enabled");
	}
	else if(((m_TileIndex == TILE_TELE_GUN_DISABLE) || (m_TileFIndex == TILE_TELE_GUN_DISABLE)) && m_Core.m_HasTelegunGun)
	{
		m_Core.m_HasTelegunGun = false;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport gun disabled");
	}

	if(((m_TileIndex == TILE_TELE_GRENADE_ENABLE) || (m_TileFIndex == TILE_TELE_GRENADE_ENABLE)) && !m_Core.m_HasTelegunGrenade)
	{
		m_Core.m_HasTelegunGrenade = true;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport grenade enabled");
	}
	else if(((m_TileIndex == TILE_TELE_GRENADE_DISABLE) || (m_TileFIndex == TILE_TELE_GRENADE_DISABLE)) && m_Core.m_HasTelegunGrenade)
	{
		m_Core.m_HasTelegunGrenade = false;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport grenade disabled");
	}

	if(((m_TileIndex == TILE_TELE_LASER_ENABLE) || (m_TileFIndex == TILE_TELE_LASER_ENABLE)) && !m_Core.m_HasTelegunLaser)
	{
		m_Core.m_HasTelegunLaser = true;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport laser enabled");
	}
	else if(((m_TileIndex == TILE_TELE_LASER_DISABLE) || (m_TileFIndex == TILE_TELE_LASER_DISABLE)) && m_Core.m_HasTelegunLaser)
	{
		m_Core.m_HasTelegunLaser = false;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport laser disabled");
	}

	// stopper
	if(m_Core.m_Vel.y > 0 && (m_MoveRestrictions & CANTMOVE_DOWN))
	{
		m_Core.m_Jumped = 0;
		m_Core.m_JumpedTotal = 0;
	}
	ApplyMoveRestrictions();

	// handle switch tiles
	const int SwitchType = Collision()->GetSwitchType(MapIndex);
	const int SwitchNumber = Collision()->GetSwitchNumber(MapIndex);
	const int SwitchDelay = Collision()->GetSwitchDelay(MapIndex);
	if(SwitchType == TILE_SWITCHOPEN && Team() != TEAM_SUPER && SwitchNumber > 0)
	{
		Switchers()[SwitchNumber].m_aStatus[Team()] = true;
		Switchers()[SwitchNumber].m_aEndTick[Team()] = 0;
		Switchers()[SwitchNumber].m_aType[Team()] = TILE_SWITCHOPEN;
		Switchers()[SwitchNumber].m_aLastUpdateTick[Team()] = Server()->Tick();
	}
	else if(SwitchType == TILE_SWITCHTIMEDOPEN && Team() != TEAM_SUPER && SwitchNumber > 0)
	{
		Switchers()[SwitchNumber].m_aStatus[Team()] = true;
		Switchers()[SwitchNumber].m_aEndTick[Team()] = Server()->Tick() + 1 + SwitchDelay * Server()->TickSpeed();
		Switchers()[SwitchNumber].m_aType[Team()] = TILE_SWITCHTIMEDOPEN;
		Switchers()[SwitchNumber].m_aLastUpdateTick[Team()] = Server()->Tick();
	}
	else if(SwitchType == TILE_SWITCHTIMEDCLOSE && Team() != TEAM_SUPER && SwitchNumber > 0)
	{
		Switchers()[SwitchNumber].m_aStatus[Team()] = false;
		Switchers()[SwitchNumber].m_aEndTick[Team()] = Server()->Tick() + 1 + SwitchDelay * Server()->TickSpeed();
		Switchers()[SwitchNumber].m_aType[Team()] = TILE_SWITCHTIMEDCLOSE;
		Switchers()[SwitchNumber].m_aLastUpdateTick[Team()] = Server()->Tick();
	}
	else if(SwitchType == TILE_SWITCHCLOSE && Team() != TEAM_SUPER && SwitchNumber > 0)
	{
		Switchers()[SwitchNumber].m_aStatus[Team()] = false;
		Switchers()[SwitchNumber].m_aEndTick[Team()] = 0;
		Switchers()[SwitchNumber].m_aType[Team()] = TILE_SWITCHCLOSE;
		Switchers()[SwitchNumber].m_aLastUpdateTick[Team()] = Server()->Tick();
	}
	else if(SwitchType == TILE_FREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
		{
			Freeze(SwitchDelay);
		}
	}
	else if(SwitchType == TILE_DFREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
			m_Core.m_DeepFrozen = true;
	}
	else if(SwitchType == TILE_DUNFREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
			m_Core.m_DeepFrozen = false;
	}
	else if(SwitchType == TILE_LFREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
		{
			m_Core.m_LiveFrozen = true;
		}
	}
	else if(SwitchType == TILE_LUNFREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
		{
			m_Core.m_LiveFrozen = false;
		}
	}
	else if(SwitchType == TILE_HIT_ENABLE && m_Core.m_HammerHitDisabled && SwitchDelay == WEAPON_HAMMER)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can hammer hit others");
		m_Core.m_HammerHitDisabled = false;
	}
	else if(SwitchType == TILE_HIT_DISABLE && !(m_Core.m_HammerHitDisabled) && SwitchDelay == WEAPON_HAMMER)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't hammer hit others");
		m_Core.m_HammerHitDisabled = true;
	}
	else if(SwitchType == TILE_HIT_ENABLE && m_Core.m_ShotgunHitDisabled && SwitchDelay == WEAPON_SHOTGUN)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can shoot others with shotgun");
		m_Core.m_ShotgunHitDisabled = false;
	}
	else if(SwitchType == TILE_HIT_DISABLE && !(m_Core.m_ShotgunHitDisabled) && SwitchDelay == WEAPON_SHOTGUN)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't shoot others with shotgun");
		m_Core.m_ShotgunHitDisabled = true;
	}
	else if(SwitchType == TILE_HIT_ENABLE && m_Core.m_GrenadeHitDisabled && SwitchDelay == WEAPON_GRENADE)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can shoot others with grenade");
		m_Core.m_GrenadeHitDisabled = false;
	}
	else if(SwitchType == TILE_HIT_DISABLE && !(m_Core.m_GrenadeHitDisabled) && SwitchDelay == WEAPON_GRENADE)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't shoot others with grenade");
		m_Core.m_GrenadeHitDisabled = true;
	}
	else if(SwitchType == TILE_HIT_ENABLE && m_Core.m_LaserHitDisabled && SwitchDelay == WEAPON_LASER)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can shoot others with laser");
		m_Core.m_LaserHitDisabled = false;
	}
	else if(SwitchType == TILE_HIT_DISABLE && !(m_Core.m_LaserHitDisabled) && SwitchDelay == WEAPON_LASER)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't shoot others with laser");
		m_Core.m_LaserHitDisabled = true;
	}
	else if(SwitchType == TILE_JUMP)
	{
		int NewJumps = SwitchDelay;
		if(NewJumps == 255)
		{
			NewJumps = -1;
		}

		if(NewJumps != m_Core.m_Jumps)
		{
			char aBuf[256];
			if(NewJumps == -1)
				str_copy(aBuf, "You only have your ground jump now");
			else if(NewJumps == 1)
				str_format(aBuf, sizeof(aBuf), "You can jump %d time", NewJumps);
			else
				str_format(aBuf, sizeof(aBuf), "You can jump %d times", NewJumps);
			GameServer()->SendChatTarget(GetPlayer()->GetCid(), aBuf);
			m_Core.m_Jumps = NewJumps;
		}
	}
	else if(SwitchType == TILE_ADD_TIME && !m_LastPenalty)
	{
		const int Minutes = SwitchDelay;
		const int Seconds = SwitchNumber;
		int Team = Teams()->m_Core.Team(m_Core.m_Id);

		m_StartTime -= (Minutes * 60 + Seconds) * Server()->TickSpeed();

		if((g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO || (Team != TEAM_FLOCK && !Teams()->TeamFlock(Team))) && Team != TEAM_SUPER)
		{
			for(int i = 0; i < Server()->MaxClients(); i++)
			{
				if(Teams()->m_Core.Team(i) == Team && i != m_Core.m_Id && GameServer()->m_apPlayers[i])
				{
					CCharacter *pChar = GameServer()->m_apPlayers[i]->GetCharacter();

					if(pChar)
						pChar->m_StartTime = m_StartTime;
				}
			}
		}

		m_LastPenalty = true;
	}
	else if(SwitchType == TILE_SUBTRACT_TIME && !m_LastBonus)
	{
		const int Minutes = SwitchDelay;
		const int Seconds = SwitchNumber;
		int Team = Teams()->m_Core.Team(m_Core.m_Id);

		m_StartTime += (Minutes * 60 + Seconds) * Server()->TickSpeed();
		if(m_StartTime > Server()->Tick())
			m_StartTime = Server()->Tick();

		if((g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO || (Team != TEAM_FLOCK && !Teams()->TeamFlock(Team))) && Team != TEAM_SUPER)
		{
			for(int i = 0; i < Server()->MaxClients(); i++)
			{
				if(Teams()->m_Core.Team(i) == Team && i != m_Core.m_Id && GameServer()->m_apPlayers[i])
				{
					CCharacter *pChar = GameServer()->m_apPlayers[i]->GetCharacter();

					if(pChar)
						pChar->m_StartTime = m_StartTime;
				}
			}
		}

		m_LastBonus = true;
	}

	if(SwitchType != TILE_ADD_TIME)
	{
		m_LastPenalty = false;
	}

	if(SwitchType != TILE_SUBTRACT_TIME)
	{
		m_LastBonus = false;
	}

	int z = Collision()->IsTeleport(MapIndex);
	if(!g_Config.m_SvOldTeleportHook && !g_Config.m_SvOldTeleportWeapons && z && !Collision()->TeleOuts(z - 1).empty())
	{
		if(m_Core.m_Super || m_Core.m_Invincible)
			return;
		int TeleOut = GameWorld()->m_Core.RandomOr0(Collision()->TeleOuts(z - 1).size());
		m_Core.m_Pos = Collision()->TeleOuts(z - 1)[TeleOut];
		if(!g_Config.m_SvTeleportHoldHook)
		{
			ResetHook();
		}
		if(g_Config.m_SvTeleportLoseWeapons)
			ResetPickups();
		return;
	}
	const int EvilTeleport = Collision()->IsEvilTeleport(MapIndex);
	if(EvilTeleport && !Collision()->TeleOuts(EvilTeleport - 1).empty())
	{
		if(m_Core.m_Super || m_Core.m_Invincible)
			return;
		int TeleOut = GameWorld()->m_Core.RandomOr0(Collision()->TeleOuts(EvilTeleport - 1).size());
		m_Core.m_Pos = Collision()->TeleOuts(EvilTeleport - 1)[TeleOut];
		if(!g_Config.m_SvOldTeleportHook && !g_Config.m_SvOldTeleportWeapons)
		{
			m_Core.m_Vel = vec2(0, 0);

			if(!g_Config.m_SvTeleportHoldHook)
			{
				ResetHook();
				GameWorld()->ReleaseHooked(GetPlayer()->GetCid());
			}
			if(g_Config.m_SvTeleportLoseWeapons)
			{
				ResetPickups();
			}
		}
		return;
	}
	if(Collision()->IsCheckEvilTeleport(MapIndex))
	{
		if(m_Core.m_Super || m_Core.m_Invincible)
			return;
		// first check if there is a TeleCheckOut for the current recorded checkpoint, if not check previous checkpoints
		for(int k = m_TeleCheckpoint - 1; k >= 0; k--)
		{
			if(!Collision()->TeleCheckOuts(k).empty())
			{
				int TeleOut = GameWorld()->m_Core.RandomOr0(Collision()->TeleCheckOuts(k).size());
				m_Core.m_Pos = Collision()->TeleCheckOuts(k)[TeleOut];
				m_Core.m_Vel = vec2(0, 0);

				if(!g_Config.m_SvTeleportHoldHook)
				{
					ResetHook();
					GameWorld()->ReleaseHooked(GetPlayer()->GetCid());
				}

				return;
			}
		}
		// if no checkpointout have been found (or if there no recorded checkpoint), teleport to start
		vec2 SpawnPos;
		if(GameServer()->m_pController->CanSpawn(m_pPlayer->GetTeam(), &SpawnPos, GetPlayer()->GetCid()))
		{
			m_Core.m_Pos = SpawnPos;
			m_Core.m_Vel = vec2(0, 0);

			if(!g_Config.m_SvTeleportHoldHook)
			{
				ResetHook();
				GameWorld()->ReleaseHooked(GetPlayer()->GetCid());
			}
		}
		return;
	}
	if(Collision()->IsCheckTeleport(MapIndex))
	{
		if(m_Core.m_Super || m_Core.m_Invincible)
			return;
		// first check if there is a TeleCheckOut for the current recorded checkpoint, if not check previous checkpoints
		for(int k = m_TeleCheckpoint - 1; k >= 0; k--)
		{
			if(!Collision()->TeleCheckOuts(k).empty())
			{
				int TeleOut = GameWorld()->m_Core.RandomOr0(Collision()->TeleCheckOuts(k).size());
				m_Core.m_Pos = Collision()->TeleCheckOuts(k)[TeleOut];

				if(!g_Config.m_SvTeleportHoldHook)
				{
					ResetHook();
				}

				return;
			}
		}
		// if no checkpointout have been found (or if there no recorded checkpoint), teleport to start
		vec2 SpawnPos;
		if(GameServer()->m_pController->CanSpawn(m_pPlayer->GetTeam(), &SpawnPos, GetPlayer()->GetCid()))
		{
			m_Core.m_Pos = SpawnPos;

			if(!g_Config.m_SvTeleportHoldHook)
			{
				ResetHook();
			}
		}
		return;
	}
}

void CCharacter::HandleTuneLayer()
{
	m_TuneZoneOld = m_TuneZone;
	int CurrentIndex = Collision()->GetMapIndex(m_Pos);
	// <FoxNet
	if(m_TuneZoneOverride == -1)
	{
		m_TuneZone = Collision()->IsTune(CurrentIndex);
	}
	else
	{
		// tune zone will be always 0 with override to not send sv_tuneparams messages
		m_TuneZone = 0;
	}

	m_Core.m_Tuning = *GetCurrentTuning(); // throw tunings from specific zone into gamecore
	if(m_TuneOverridesChanged)
	{
		m_TuneOverridesChanged = false;
		GameServer()->SendTuningParams(m_pPlayer->GetCid(), GetOverriddenTuneZone());
	}
	// FoxNet>
	if(m_TuneZone != m_TuneZoneOld) // don't send tunigs all the time
	{
		// send zone msgs
		SendZoneMsgs();
	}
}

void CCharacter::SendZoneMsgs()
{
	// send zone leave msg
	// (m_TuneZoneOld >= 0: avoid zone leave msgs on spawn)
	if(m_TuneZoneOld >= 0 && GameServer()->m_aaZoneLeaveMsg[m_TuneZoneOld][0])
	{
		const char *pCur = GameServer()->m_aaZoneLeaveMsg[m_TuneZoneOld];
		const char *pPos;
		while((pPos = str_find(pCur, "\\n")))
		{
			char aBuf[256];
			str_copy(aBuf, pCur, pPos - pCur + 1);
			aBuf[pPos - pCur + 1] = '\0';
			pCur = pPos + 2;
			GameServer()->SendChatTarget(m_pPlayer->GetCid(), aBuf);
		}
		GameServer()->SendChatTarget(m_pPlayer->GetCid(), pCur);
	}
	// send zone enter msg
	if(GameServer()->m_aaZoneEnterMsg[m_TuneZone][0])
	{
		const char *pCur = GameServer()->m_aaZoneEnterMsg[m_TuneZone];
		const char *pPos;
		while((pPos = str_find(pCur, "\\n")))
		{
			char aBuf[256];
			str_copy(aBuf, pCur, pPos - pCur + 1);
			aBuf[pPos - pCur + 1] = '\0';
			pCur = pPos + 2;
			GameServer()->SendChatTarget(m_pPlayer->GetCid(), aBuf);
		}
		GameServer()->SendChatTarget(m_pPlayer->GetCid(), pCur);
	}
}

IAntibot *CCharacter::Antibot()
{
	return GameServer()->Antibot();
}

void CCharacter::SetTeams(CGameTeams *pTeams)
{
	m_pTeams = pTeams;
	m_Core.SetTeamsCore(&m_pTeams->m_Core);
}

bool CCharacter::TrySetRescue(int RescueMode)
{
	bool Set = false;
	if(g_Config.m_SvRescue || ((g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO || Team() > TEAM_FLOCK) && Teams()->IsValidTeamNumber(Team())))
	{
		// Check for nearby freeze pickups as well as FoxNet quad freeze.
		bool InFreezePickup = false;
		if(!m_Core.m_IsInFreeze && !m_InsideQuadFreeze)
		{
			CEntity *apEnts[9];
			int Num = GameWorld()->FindEntities(m_Pos, GetProximityRadius() + CPickup::ms_CollisionExtraSize, apEnts, std::size(apEnts), CGameWorld::ENTTYPE_PICKUP, MultiMapIdx());
			for(int i = 0; i < Num; ++i)
			{
				CPickup *pPickup = static_cast<CPickup *>(apEnts[i]);
				if(pPickup->Type() == POWERUP_FREEZE)
				{
					// This uses a separate variable InFreezePickup instead of setting m_Core.m_IsInFreeze
					// as the latter causes freezebars to flicker when standing in the freeze range of a
					// freeze pickup. When the same code for client prediction is added, the freezebars
					// still flicker, but only when standing at the edge of the freeze pickup's freeze range.
					InFreezePickup = true;
					break;
				}
			}
		}

		if(!m_Core.m_IsInFreeze && !m_InsideQuadFreeze && IsGrounded() && !m_Core.m_DeepFrozen && !InFreezePickup)
		{
			ForceSetRescue(RescueMode);
			Set = true;
		}
	}

	return Set;
}

void CCharacter::ForceSetRescue(int RescueMode)
{
	m_aRescueTee[RescueMode].Save(this);
	m_aSetSavePos[RescueMode] = true;
}

void CCharacter::DDRaceTick()
{
	mem_copy(&m_Input, &m_SavedInput, sizeof(m_Input));
	GameServer()->m_pController->SetArmorProgress(this, m_FreezeTime);
	if(m_Input.m_Direction != 0 || m_Input.m_Jump != 0)
		m_LastMove = Server()->Tick();

	// <FoxNet
	if(m_Snake.Active())
	{
		m_Snake.OnInput(m_Input);
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
		m_Input.m_Hook = 0;
	}
	if(m_Ufo.Active())
	{
		m_Ufo.OnInput(m_Input);
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
	}
	if(m_Spider.Active())
	{
		m_Spider.OnInput(m_Input);
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
	}
	// FoxNet>

	if(m_Core.m_LiveFrozen && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
		// Hook is possible in live freeze
	}
	if(m_FreezeTime > 0)
	{
		if(m_FreezeTime % Server()->TickSpeed() == Server()->TickSpeed() - 1)
		{
			GameServer()->CreateDamageInd(m_Pos, 0, (m_FreezeTime + 1) / Server()->TickSpeed(), TeamMask() & GameServer()->ClientsMaskExcludeClientVersionAndHigher(VERSION_DDNET_NEW_HUD));
		}
		m_FreezeTime--;
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
		m_Input.m_Hook = 0;
		if(m_FreezeTime == 1)
			Unfreeze();
	}

	HandleTuneLayer(); // need this before coretick

	// check if the tee is in any type of freeze
	int Index = Collision()->GetPureMapIndex(m_Pos);
	const int aTiles[] = {
		Collision()->GetTileIndex(Index),
		Collision()->GetFrontTileIndex(Index),
		Collision()->GetSwitchType(Index)};
	m_Core.m_IsInFreeze = false;
	for(const int Tile : aTiles)
	{
		if(Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE || Tile == TILE_DEATH)
		{
			m_Core.m_IsInFreeze = true;
			break;
		}
	}
	m_Core.m_IsInFreeze |= (Collision()->GetCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetFrontCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetFrontCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetFrontCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetFrontCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH);

	// look for save position for rescue feature
	// always update auto rescue
	TrySetRescue(RESCUEMODE_AUTO);

	m_Core.m_Id = GetPlayer()->GetCid();
	m_Core.m_MultiMapIdx = MultiMapIdx();
}

void CCharacter::DDRacePostCoreTick()
{
	m_Time = (float)(Server()->Tick() - m_StartTime) / ((float)Server()->TickSpeed());

	if(m_Core.m_EndlessHook || (m_Core.m_Super && g_Config.m_SvEndlessSuperHook))
		m_Core.m_HookTick = 0;

	m_FrozenLastTick = false;

	if(m_Core.m_DeepFrozen && !m_Core.m_Super && !m_Core.m_Invincible)
		Freeze();

	// following jump rules can be overridden by tiles, like Refill Jumps, Stopper and Wall Jump
	if(m_Core.m_Jumps == -1)
	{
		// The player has only one ground jump, so their feet are always dark
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_Jumps == 0)
	{
		// The player has no jumps at all, so their feet are always dark
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_Jumps == 1 && m_Core.m_Jumped > 0)
	{
		// If the player has only one jump, each jump is the last one
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_JumpedTotal < m_Core.m_Jumps - 1 && m_Core.m_Jumped > 1)
	{
		// The player has not yet used up all their jumps, so their feet remain light
		m_Core.m_Jumped = 1;
	}

	if((m_Core.m_Super || m_Core.m_EndlessJump) && m_Core.m_Jumped > 1)
	{
		// Super players and players with infinite jumps always have light feet
		m_Core.m_Jumped = 1;
	}

	int CurrentIndex = Collision()->GetMapIndex(m_Pos);
	HandleSkippableTiles(CurrentIndex);
	if(!m_Alive)
		return;

	// handle Anti-Skip tiles
	std::vector<int> vIndices = Collision()->GetMapIndices(m_PrevPos, m_Pos);
	if(!vIndices.empty())
	{
		for(int &Index : vIndices)
		{
			HandleTiles(Index);
			if(!m_Alive)
				return;
		}
	}
	else
	{
		HandleTiles(CurrentIndex);
		if(!m_Alive)
			return;
	}
	// teleport gun
	if(m_TeleGunTeleport)
	{
		GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), TeamMask());
		m_Core.m_Pos = m_TeleGunPos;
		if(!m_IsBlueTeleGunTeleport)
			m_Core.m_Vel = vec2(0, 0);
		GameServer()->CreateDeath(m_TeleGunPos, m_pPlayer->GetCid(), TeamMask());
		GameServer()->CreateSound(m_TeleGunPos, SOUND_WEAPON_SPAWN, TeamMask());
		m_TeleGunTeleport = false;
		m_IsBlueTeleGunTeleport = false;
	}

	HandleBroadcast();
}

bool CCharacter::FreezeForce(int Ticks)
{
	m_Armor = 0;
	m_FreezeTime = Ticks;
	m_Core.m_FreezeStart = Server()->Tick();
	return true;
}

bool CCharacter::FreezeTicks(int Ticks)
{
	if(Ticks <= 0 || m_Core.m_Super || m_Core.m_Invincible || m_FreezeTime > Ticks)
		return false;
	if(m_FreezeTime == 0 || m_Core.m_FreezeStart < Server()->Tick() - Server()->TickSpeed())
	{
		FreezeForce(Ticks);
		return true;
	}
	return false;
}

bool CCharacter::Freeze(int Seconds)
{
	if(Seconds <= 0 || m_Core.m_Super || m_Core.m_Invincible || m_FreezeTime > Seconds * Server()->TickSpeed())
		return false;
	if(m_FreezeTime == 0 || m_Core.m_FreezeStart < Server()->Tick() - Server()->TickSpeed())
	{
		FreezeForce(Seconds * Server()->TickSpeed());
		return true;
	}
	return false;
}

bool CCharacter::Freeze()
{
	return Freeze(g_Config.m_SvFreezeDelay);
}

bool CCharacter::Unfreeze()
{
	if(m_FreezeTime > 0)
	{
		m_Armor = 10;
		if(m_Core.m_ActiveWeapon >= 0 && !m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Got)
		{
			for(int i = 0; i < NUM_EXTRA_WEAPONS; i++)
			{
				if(m_Core.m_aWeapons[i].m_Got)
				{
					SetActiveWeapon(i);
					break;
				}
				else
					SetActiveWeapon(WEAPON_NONE);
			}
		}
		m_FreezeTime = 0;
		m_Core.m_FreezeStart = 0;
		m_FrozenLastTick = true;
		return true;
	}
	return false;
}

void CCharacter::ResetJumps()
{
	m_Core.m_JumpedTotal = 0;
	m_Core.m_Jumped = 0;
}

void CCharacter::GiveWeapon(int Weapon, bool Remove)
{
	if(Weapon == WEAPON_NINJA)
	{
		if(Remove)
			RemoveNinja();
		else
			GiveNinja();
		return;
	}

	if(Remove)
	{
		if(GetActiveWeapon() == Weapon)
		{
			SetActiveWeapon(WEAPON_GUN);
			// <FoxNet
			if(!GetWeaponGot(WEAPON_GUN))
				SetActiveWeapon(WEAPON_NONE); // FoxNet>
		}
	}
	else
	{
		m_Core.m_aWeapons[Weapon].m_Ammo = -1;
	}

	m_Core.m_aWeapons[Weapon].m_Got = !Remove;
}

void CCharacter::GiveAllWeapons()
{
	for(int i = WEAPON_GUN; i < NUM_WEAPONS - 1; i++)
	{
		GiveWeapon(i);
	}
}

void CCharacter::ResetPickups()
{
	for(int i = WEAPON_SHOTGUN; i < NUM_EXTRA_WEAPONS - 1; i++)
	{
		m_Core.m_aWeapons[i].m_Got = false;
		if(m_Core.m_ActiveWeapon == i)
			SetWeapon(WEAPON_GUN);
	}
}

void CCharacter::SetEndlessHook(bool Enable)
{
	if(m_Core.m_EndlessHook == Enable)
	{
		return;
	}
	GameServer()->SendChatTarget(GetPlayer()->GetCid(), Enable ? "Endless hook has been activated" : "Endless hook has been deactivated");

	m_Core.m_EndlessHook = Enable;
}

void CCharacter::Pause(bool Pause)
{
	m_Paused = Pause;
	if(Pause)
	{
		GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = nullptr;
		GameServer()->m_World.RemoveEntity(this);

		if(m_Core.HookedPlayer() != -1) // Keeping hook would allow cheats
		{
			ResetHook();
			GameWorld()->ReleaseHooked(GetPlayer()->GetCid());
		}
		m_PausedTick = Server()->Tick();
	}
	else
	{
		m_Core.m_Vel = vec2(0, 0);
		GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = &m_Core;
		GameServer()->m_World.InsertEntity(this);
		if(m_Core.m_FreezeStart > 0 && m_PausedTick >= 0)
		{
			m_Core.m_FreezeStart += Server()->Tick() - m_PausedTick;
		}
	}
}

void CCharacter::DDRaceInit()
{
	m_Paused = false;
	m_DDRaceState = ERaceState::NONE;
	m_PrevPos = m_Pos;
	std::fill(std::begin(m_aSetSavePos), std::end(m_aSetSavePos), false);
	m_LastBroadcast = 0;
	m_TeamBeforeSuper = 0;
	m_Core.m_Id = GetPlayer()->GetCid();
	m_Core.m_MultiMapIdx = MultiMapIdx();
	m_TeleCheckpoint = 0;
	m_Core.m_EndlessHook = g_Config.m_SvEndlessDrag;
	if(g_Config.m_SvHit)
	{
		m_Core.m_HammerHitDisabled = false;
		m_Core.m_ShotgunHitDisabled = false;
		m_Core.m_GrenadeHitDisabled = false;
		m_Core.m_LaserHitDisabled = false;
	}
	else
	{
		m_Core.m_HammerHitDisabled = true;
		m_Core.m_ShotgunHitDisabled = true;
		m_Core.m_GrenadeHitDisabled = true;
		m_Core.m_LaserHitDisabled = true;
	}
	m_Core.m_Jumps = 2;

	int Team = Teams()->m_Core.Team(m_Core.m_Id);

	if(Teams()->TeamLocked(Team) && !Teams()->TeamFlock(Team))
	{
		for(int i = 0; i < Server()->MaxClients(); i++)
		{
			if(Teams()->m_Core.Team(i) == Team && i != m_Core.m_Id && GameServer()->m_apPlayers[i])
			{
				CCharacter *pChar = GameServer()->m_apPlayers[i]->GetCharacter();

				if(pChar)
				{
					m_DDRaceState = pChar->m_DDRaceState;
					m_StartTime = pChar->m_StartTime;
				}
			}
		}
	}

	if(g_Config.m_SvTeam == SV_TEAM_MANDATORY && Team == TEAM_FLOCK)
	{
		GameServer()->SendStartWarning(GetPlayer()->GetCid(), "Please join a team before you start");
	}
}

bool CCharacter::Rescue()
{
	if(m_aSetSavePos[GetPlayer()->m_RescueMode] && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		if(m_LastRescue + (int64_t)g_Config.m_SvRescueDelay * Server()->TickSpeed() > Server()->Tick() && !Teams()->IsPractice(Team()))
		{
			char aBuf[256];
			str_format(aBuf, sizeof(aBuf), "You have to wait %d seconds until you can rescue yourself", (int)((m_LastRescue + (int64_t)g_Config.m_SvRescueDelay * Server()->TickSpeed() - Server()->Tick()) / Server()->TickSpeed()));
			GameServer()->SendChatTarget(GetPlayer()->GetCid(), aBuf);
			return false;
		}

		m_LastRescue = Server()->Tick();
		int StartTime = m_StartTime;
		ERaceState DDRaceState = m_DDRaceState;
		m_aRescueTee[GetPlayer()->m_RescueMode].Load(this);
		// Don't load these from saved tee:
		m_Core.m_Vel = vec2(0, 0);
		m_Core.m_HookState = HOOK_IDLE;
		m_StartTime = StartTime;
		m_DDRaceState = DDRaceState;
		m_SavedInput.m_Direction = 0;
		m_SavedInput.m_Jump = 0;
		// simulate releasing the fire button
		if((m_SavedInput.m_Fire & 1) != 0)
			m_SavedInput.m_Fire++;
		m_SavedInput.m_Fire &= INPUT_STATE_MASK;
		m_SavedInput.m_Hook = 0;
		m_pPlayer->Pause(CPlayer::PAUSE_NONE, true);
		return true;
	}
	return false;
}

CClientMask CCharacter::TeamMask()
{
	return GetCachedTeamMask(m_TeamMaskCache, -1, CGameContext::FLAG_SIX | CGameContext::FLAG_SIXUP);
}

CClientMask CCharacter::TeamMaskExceptSelfAndSixup()
{
	return GetCachedTeamMask(m_TeamMaskExceptSelfAndSixupCache, GetPlayer()->GetCid(), CGameContext::FLAG_SIX);
}

CClientMask CCharacter::TeamMaskExceptSixup()
{
	return GetCachedTeamMask(m_TeamMaskExceptSixupCache, -1, CGameContext::FLAG_SIX);
}

CClientMask CCharacter::GetCachedTeamMask(CMaskCache &Cache, int ExceptId, int VersionFlags)
{
	const int64_t CurrentTick = Server()->Tick();

	if(Cache.m_Tick == CurrentTick)
		return Cache.m_Mask;

	Cache.m_Mask = Teams()->TeamMask(Team(), MultiMapIdx(), ExceptId, GetPlayer()->GetCid(), VersionFlags);
	Cache.m_Tick = CurrentTick;
	return Cache.m_Mask;
}

void CCharacter::SetPosition(const vec2 &Position)
{
	m_Core.m_Pos = Position;
}

void CCharacter::Move(vec2 RelPos)
{
	m_Core.m_Pos += RelPos;
}

void CCharacter::ResetVelocity()
{
	m_Core.m_Vel = vec2(0, 0);
}

void CCharacter::SetVelocity(vec2 NewVelocity)
{
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, NewVelocity);
}

// The method is needed only to reproduce 'shotgun bug' ddnet#5258
// Use SetVelocity() instead.
void CCharacter::SetRawVelocity(vec2 NewVelocity)
{
	m_Core.m_Vel = NewVelocity;
}

void CCharacter::AddVelocity(vec2 Addition)
{
	SetVelocity(m_Core.m_Vel + Addition);
}

void CCharacter::ForceSetPos(vec2 Pos)
{
	m_Pos = Pos;
	m_Core.m_Pos = Pos;
}

// <FoxNet
void CCharacter::ResettleCore()
{
	m_Core.Quantize();
	m_Pos = m_Core.m_Pos;

	m_ReckoningTick = Server()->Tick();
	m_SendCore = m_Core;
	m_ReckoningCore = m_Core;
	m_Core.m_Reset = false;
}
// FoxNet>

void CCharacter::ApplyMoveRestrictions()
{
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, m_Core.m_Vel);
}

void CCharacter::SwapClients(int Client1, int Client2)
{
	const int HookedPlayer = m_Core.HookedPlayer();
	m_Core.SetHookedPlayer(HookedPlayer == Client1 ? Client2 : HookedPlayer == Client2 ? Client1 :
											     HookedPlayer);
}

// <FoxNet
CAccountSession *CCharacter::Acc()
{
	return &GameServer()->m_aAccounts[GetPlayer()->GetCid()];
}

void CCharacter::OnDie(int Killer, int Weapon, bool SendKillMsg)
{
	for(CServerComponent *pComponent : GameServer()->m_vpComponents)
		pComponent->OnCharacterDie(GetPlayer()->GetCid(), Killer, Weapon, SendKillMsg);

	if(!Server()->IsRconAuthed(GetPlayer()->GetCid()))
		GameServer()->UnsetTelekinesis(GetPlayer()->GetCid());

	if(g_Config.m_SvWeaponDropsResetOnDeath)
	{
		for(CPickupDrop *pPickup : GetPlayer()->m_vPickupDrops)
		{
			if(pPickup)
				pPickup->Reset(false);
		}
		GetPlayer()->m_vPickupDrops.clear();
	}

	if(Acc()->m_LoggedIn)
		Acc()->m_Deaths++;

	if(g_Config.m_SvWeaponDrops && g_Config.m_SvWeaponDropsOnDeath)
	{
		for(int W = NUM_WEAPONS; W < NUM_EXTRA_WEAPONS; W++)
		{
			if(GetWeaponGot(W))
				DropWeapon(W, m_Core.m_Vel + random_direction() * 3);
		}
	}

	m_Snake.OnPlayerDeath();
	m_Ufo.OnPlayerDeath();
	m_Spider.OnPlayerDeath();

	GetPlayer()->ClearBroadcast();
}

CClientMask CCharacter::CosmeticMask(EItemType Type)
{
	return Teams()->CosmeticMask(Team(), MultiMapIdx(), GetPlayer()->GetCid(), Type, false);
}
CClientMask CCharacter::OppositeCosmeticMask(EItemType Type)
{
	return Teams()->CosmeticMask(Team(), MultiMapIdx(), GetPlayer()->GetCid(), Type, true);
}

bool CCharacter::StartDash()
{
	// The direction vanilla FireWeapon uses, which is the one the client predicts this shot with
	const vec2 Target = vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY);
	if(length(Target) <= 0.001f)
		return false;

	// Exactly what firing the vanilla ninja sets up, because the client predicts this with its own
	// ninja code: WEAPON_DASH is snapped as WEAPON_NINJA, so a ninja is what the client sees
	m_NinjaHitClients.reset();
	m_Core.m_Ninja.m_ActivationDir = normalize(Target);
	m_Core.m_Ninja.m_CurrentMoveTime = g_pData->m_Weapons.m_Ninja.m_Movetime * Server()->TickSpeed() / 1000;

	// clamp to prevent massive MoveBox calculation lag with SG bug
	m_Core.m_Ninja.m_OldVelAmount = std::clamp(length(m_Core.m_Vel), 0.0f, 6000.0f);

	// HandleNinja runs before the shot that starts a dash and HandleDash after it, so without this
	// the server would be a tick ahead of the client for the whole dash
	m_DashFireTick = Server()->Tick();

	GameServer()->CreateSound(m_Pos, SOUND_NINJA_FIRE, TeamMask());
	return true;
}

void CCharacter::HandleDash()
{
	if(m_Core.m_ActiveWeapon != WEAPON_DASH)
		return;

	if(m_DashFireTick == Server()->Tick())
		return;

	// HandleNinja's movement, without its timeout, its forced weapon and its hits. Only the dashers
	// own position may change, so hiders still cannot shove each other around.
	m_Core.m_Ninja.m_CurrentMoveTime--;

	if(m_Core.m_Ninja.m_CurrentMoveTime == 0)
	{
		// reset velocity
		m_Core.m_Vel = m_Core.m_Ninja.m_ActivationDir * m_Core.m_Ninja.m_OldVelAmount;
	}

	if(m_Core.m_Ninja.m_CurrentMoveTime > 0)
	{
		// Set velocity
		m_Core.m_Vel = m_Core.m_Ninja.m_ActivationDir * g_pData->m_Weapons.m_Ninja.m_Velocity;
		vec2 GroundElasticity = vec2(
			GetCurrentTuning()->m_GroundElasticityX,
			GetCurrentTuning()->m_GroundElasticityY);

		Collision()->MoveBox(&m_Core.m_Pos, &m_Core.m_Vel, vec2(GetProximityRadius(), GetProximityRadius()), GroundElasticity);

		// reset velocity so the client doesn't predict stuff
		ResetVelocity();
	}
}

void CCharacter::FoxNetTick()
{
	UpdateCosmeticTunes();

	HandleSpawnSolo();
	HandleDash();

	m_Snake.Tick();
	m_Ufo.Tick();
	m_Spider.Tick();

	if(GetPlayer()->m_vPickupDrops.size() > (size_t)(g_Config.m_SvWeaponDropsMaxPerPlayer))
	{
		// remove oldest drop
		(*GetPlayer()->m_vPickupDrops.begin())->Reset(false);
	}

	if(m_IsRainbowHooked && GetPowerHooked() != HOOKTYPE_RAINBOW)
	{
		m_IsRainbowHooked = false;
	}

	if(Team() != TEAM_SPECTATORS && m_Alive)
	{
		if(GetPlayer()->Cosmetics()->m_StrongBloody)
		{
			GameServer()->CreateDeath(m_Pos, GetPlayer()->GetCid(), CosmeticMask(EItemType::Death));
		}
		else if(GetPlayer()->Cosmetics()->m_Bloody || GetPowerHooked() == HOOKTYPE_BLOODY)
		{
			if(Server()->Tick() % 6 == 0)
				GameServer()->CreateDeath(m_Pos, GetPlayer()->GetCid(), CosmeticMask(EItemType::Death));
		}
	}

	float Angle = std::atan2(m_Core.m_Vel.x, -m_Core.m_Vel.y);
	bool Moving = m_Pos != m_PrevPos && GetVelocity() != vec2(0, 0);

	if(GetPlayer()->Cosmetics()->m_Trail == TRAILTYPE_STAR && Moving && Server()->Tick() % 20 == 0) // every second
		GameServer()->CreateDamageInd(m_Pos, Angle, 1, CosmeticMask(EItemType::Trail));

	if(GetPlayer()->m_SpiderHook)
	{
		if(m_Core.m_HookState != HOOK_FLYING && m_Core.m_HookState != HOOK_GRABBED)
			m_HookBasePos = m_Core.m_Pos;

		vec2 Pos = m_HookBasePos;
		vec2 CursorPos = GetCursorPos();
		vec2 HookPos = m_Core.m_HookPos;

		float HookLength = std::abs(GetCurrentTuning()->m_HookLength - 20.0f);
		HookLength = std::clamp(distance(CursorPos, Pos), -HookLength, HookLength);

		bool NoHit = m_Core.m_HookState == HOOK_RETRACT_START || (HookLength < distance(HookPos, Pos) && m_Core.m_HookState == HOOK_FLYING);
		bool AimActive = (GetPlayer()->m_PlayerFlags & PLAYERFLAG_AIM) && m_Core.m_HookState == HOOK_FLYING;

		if((NoHit || AimActive) && m_Core.m_HookState != HOOK_GRABBED)
		{
			m_Core.m_HookState = HOOK_GRABBED;
			m_Core.m_HookPos = Pos + m_Core.m_HookDir * distance(CursorPos, Pos);
		}
	}

	if(g_Config.m_SvAutoUfo && !m_Ufo.Active())
		SetUfo(true);
}

void CCharacter::FoxNetSpawn()
{
	m_Snake.OnSpawn(this);
	m_Ufo.OnSpawn(this);
	m_Spider.OnSpawn(this);
	m_PowerHookedId = -1;
	UpdateCosmeticTunes();

	bool ShouldSolo = true;
	// Both are per map, a casino map on a solo server hands out spawn solo like any normal map
	if(GameServer()->SoloMap(MultiMapIdx()) || GameServer()->ForcedSoloFor(GetPlayer()->GetCid()))
		ShouldSolo = false;

	if(Team() != TEAM_FLOCK && Teams()->TeamSize(Team()) <= 1)
		ShouldSolo = false; // Alone in a team

	if(g_Config.m_SvSoloOnSpawn > 0 && ShouldSolo && Acc()->m_Configs.m_UseSpawnSolo)
	{
		SetSpawnSolo(true);
		new CSpawnSoloIndicator(GameWorld(), GetPlayer()->GetCid(), m_Pos);
	}
}
vec2 CCharacter::GetSnappedTargetPos(int SnappingClient)
{
	vec2 Target = vec2(Core()->m_Input.m_TargetX, Core()->m_Input.m_TargetY);

	if(SnappingClient != GetPlayer()->GetCid() && Acc()->m_Inventory.m_Cosmetics.m_InverseAim)
		return -Target;

	return Target;
}

void CCharacter::HandleSpawnSolo()
{
	if(!IsAlive())
		return;
	if(Team() == TEAM_SPECTATORS)
		return;
	if(!m_Core.m_SpawnSolo)
		return;
	const int ElapsedTicks = Server()->Tick() - m_SpawnTick;
	const int NormalTicks = Server()->TickSpeed() * g_Config.m_SvSoloOnSpawn;
	if(ElapsedTicks < NormalTicks)
		return;
	if(ElapsedTicks < NormalTicks * 2 && InSpawnSoloOverlap())
		return;

	SetSpawnSolo(false);
}

bool CCharacter::InSpawnSoloOverlap()
{
	// As with cosmetic prediction, extrapolate from the last position delta.
	// The overlap check needs one server position, so it uses a fixed 0.25 s lead.
	const vec2 PredictedPos = m_Pos + (m_Pos - m_PrevPos) * (Server()->TickSpeed() * 0.25f);

	// Both players have a 192x192 box. Compare the projected box against
	// each other player's box at their current server position.
	constexpr float BoxSize = 32.0f * 6.0f;
	const CCharacterCore &OwnCore = *Core();
	for(int ClientId = 0; ClientId < Server()->MaxClients(); ClientId++)
	{
		if(ClientId == GetPlayer()->GetCid())
			continue;
		CCharacter *pOther = GameServer()->GetPlayerChar(ClientId);
		if(!pOther || !pOther->IsAlive() || pOther->IsPaused() || pOther->GetPlayer()->GetTeam() == TEAM_SPECTATORS ||
			GameWorld()->m_Core.m_apCharacters[ClientId] != pOther->Core())
			continue;
		const CCharacterCore &OtherCore = *pOther->Core();
		const bool Super = OwnCore.m_Super || OtherCore.m_Super;
		if(!g_Config.m_SvMultimapAllowInteraction && MultiMapIdx() != pOther->MultiMapIdx())
			continue;
		if(!Super && (Team() != pOther->Team() || OtherCore.m_Solo))
			continue;
		if(!Super && (OwnCore.m_CollisionDisabled || OtherCore.m_CollisionDisabled ||
				     OwnCore.m_Passive || OtherCore.m_Passive || !OwnCore.m_Collidable ||
				     !GetCurrentTuning()->m_PlayerCollision || !pOther->GetCurrentTuning()->m_PlayerCollision))
			continue;

		const vec2 OtherPos = pOther->GetPos();
		if(std::abs(PredictedPos.x - OtherPos.x) < BoxSize &&
			std::abs(PredictedPos.y - OtherPos.y) < BoxSize)
			return true;
	}
	return false;
}
void CCharacter::SetSpawnSolo(bool Set)
{
	m_Core.m_SpawnSolo = Set;
	Teams()->m_Core.SetSpawnSolo(GetPlayer()->GetCid(), Set);
}

void CCharacter::DoGunFire(vec2 ProjStartPos, vec2 Direction, vec2 MouseTarget, bool CosmeticOnly)
{
	if(!m_Core.m_Jetpack || !m_pPlayer->m_NinjaJetpack || m_Core.m_HasTelegunGun)
	{
		int Lifetime = (int)(Server()->TickSpeed() * GetCurrentTuning()->m_GunLifetime);

		const EGunType GunType = CosmeticGunType();

		// Every gun bullet is a CGunProjectile: players with no cosmetic simply get a
		// plain bullet with the normal hit indicator, cosmetic players get their effects.
		new CGunProjectile(
			GameWorld(),
			m_pPlayer->GetCid(), // Owner
			ProjStartPos, // Pos
			Direction, // Dir
			MouseTarget, // InitDir
			Lifetime, // Span
			CosmeticOnly);

		if(GunType == EGunType::Heart || GunType == EGunType::Mixed || GunType == EGunType::Spooky || GunType == EGunType::Randomizer)
			GameServer()->CreateSound(m_Pos, SOUND_PICKUP_HEALTH, CosmeticMask(EItemType::Gun));
		else if(GunType == EGunType::Laser || GunType == EGunType::Snowflake)
			GameServer()->CreateSound(m_Pos, SOUND_HOOK_LOOP, CosmeticMask(EItemType::Gun));
		else
			GameServer()->CreateSound(m_Pos, SOUND_GUN_FIRE, CosmeticMask(EItemType::Gun));
		if(!CosmeticOnly)
			GameServer()->CreateSound(m_Pos, SOUND_GUN_FIRE, OppositeCosmeticMask(EItemType::Gun));
	}
}

vec2 CCharacter::GetCursorPos()
{
	vec2 Target = vec2(Input()->m_TargetX, Input()->m_TargetY);
	return GetPlayer()->m_CameraInfo.ConvertTargetToWorld(GetPos(), Target);
}

void CCharacter::SetTuneOverride(int pZone)
{
	int Zone = std::clamp(pZone, -1, TuneZone::NUM - 1);
	if(Zone == 0)
		Zone = -1;
	m_TuneZoneOverride = Zone;
	GameServer()->SendTuningParams(-1, Zone);
}

void CCharacter::OnPlayerHook()
{
	CCharacter *pHookedTee = GameServer()->GetPlayerChar(m_Core.HookedPlayer());
	if(!pHookedTee)
		return;

	if(GetPlayer()->Cosmetics()->m_HookPower != HOOKTYPE_NORMAL)
		pHookedTee->m_PowerHookedId = m_pPlayer->GetCid();

	// set hook extra stuff
	// if(GetPlayer()->m_HookPower == ATOM && !pHookedTee->GetPlayer()->m_Atom)
	//	new CAtom(GameWorld(), pHookedTee->m_Pos, m_Core.HookedPlayer());
	// if(GetPlayer()->m_HookPower == TRAIL && !pHookedTee->GetPlayer()->m_Trail)
	//	new CTrail(GameWorld(), pHookedTee->m_Pos, m_Core.HookedPlayer());
}

int CCharacter::GetPowerHooked()
{
	if(m_PowerHookedId == -1)
		return HOOKTYPE_NORMAL;

	CCharacter *pHooker = GameServer()->GetPlayerChar(m_PowerHookedId);
	if(!pHooker || pHooker->Core()->HookedPlayer() != m_pPlayer->GetCid())
	{
		m_PowerHookedId = -1;
		return HOOKTYPE_NORMAL;
	}

	return pHooker->GetPlayer()->Cosmetics()->m_HookPower;
}

const CTuningParams *CCharacter::GetCurrentTuning()
{
	const CTuningParams *pZoneTuning = GetTuning(GetOverriddenTuneZone());
	if(m_TuneOverrides.Empty())
		return pZoneTuning;

	m_OverriddenTuning = *pZoneTuning;
	m_TuneOverrides.Apply(&m_OverriddenTuning);
	return &m_OverriddenTuning;
}

bool CCharacter::SetTune(ETuneSource Source, int Index, float Value, ETuneOp Op)
{
	if(!CTuneOverrides::IsSupported(Index))
		return false;
	if(m_TuneOverrides.Set(Source, Index, Op, Value))
		OnTuneOverridesChanged();
	return true;
}

void CCharacter::ResetTune(ETuneSource Source, int Index)
{
	if(m_TuneOverrides.Reset(Source, Index))
		OnTuneOverridesChanged();
}

void CCharacter::ResetTunes(ETuneSource Source)
{
	if(m_TuneOverrides.Reset(Source))
		OnTuneOverridesChanged();
}

void CCharacter::OnTuneOverridesChanged()
{
	m_Core.m_Tuning = *GetCurrentTuning();
	m_TuneOverridesChanged = true; // sent once in the next tick
}

EGunType CCharacter::CosmeticGunType()
{
	return HasTelegunGun() ? EGunType::None : GetPlayer()->Cosmetics()->m_GunType;
}

void CCharacter::UpdateCosmeticTunes()
{
	constexpr float CubeGunFireDelayFactor = 4.0f;

	if(CosmeticGunType() == EGunType::Cube)
		ScaleTune(ETuneSource::Cosmetic, &CTuningParams::m_GunFireDelay, CubeGunFireDelayFactor);
	else
		ResetTune(ETuneSource::Cosmetic, &CTuningParams::m_GunFireDelay);
}

void CCharacter::SetUfo(bool Set)
{
	if(Set)
		m_Spider.SetActive(false);
	m_Ufo.SetActive(Set);
}

void CCharacter::SetSpider(bool Set)
{
	if(Set)
	{
		if(g_Config.m_SvAutoUfo)
			return;
		m_Snake.SetActive(false);
		if(m_InSnake)
			return; // picked up by someone else
		m_Ufo.SetActive(false);
	}
	m_Spider.SetActive(Set);
}

void CCharacter::SetSnake(bool Active)
{
	if(Active)
		m_Spider.SetActive(false);
	m_Snake.SetActive(Active);
}

void CCharacter::SetPassive(bool Active)
{
	m_Core.m_Passive = Active;
}
void CCharacter::SetHittable(bool Active)
{
	m_Core.m_Hittable = Active;
}
void CCharacter::SetHookable(bool Active)
{
	m_Core.m_Hookable = Active;
}
void CCharacter::SetCollidable(bool Active)
{
	m_Core.m_Collidable = Active;
}

bool CCharacter::IsWeaponIndicator()
{
	return m_LastWeaponIndTick > Server()->Tick() - Server()->TickSpeed() * 10;
}

static const char *GetWeaponName(int Weapon)
{
	if(const CCustomWeaponInfo *pWeaponInfo = GetCustomWeaponInfo(Weapon))
		return pWeaponInfo->m_pDisplayName;
	return "Unknown";
}

void CCharacter::UpdateWeaponIndicator()
{
	if(!m_pPlayer->m_WeaponIndicator)
		return;

	// <FoxNet
	// The dash already has its own counter in the minigames hud, both go out as the same broadcast
	// so an indicator for it would only take that hud over
	if(GetActiveWeapon() == WEAPON_DASH)
		return;
	// FoxNet>

	char aAmmo[32] = "";
	const char *pName = GetWeaponName(GetActiveWeapon());

	char aBuf[256] = "";
	if(GetActiveWeapon() >= NUM_WEAPONS)
	{
		if(!Server()->IsSixup(m_pPlayer->GetCid()))
		{
			if(GameServer()->GetClientVersion(m_pPlayer->GetCid()) < VERSION_DDNET_NEW_HUD)
			{
				str_format(aBuf, sizeof(aBuf), "Weapon: %s%s", pName, aAmmo);
			}
			else
			{
				str_format(aBuf, sizeof(aBuf), "> %s%s", pName, aAmmo);
			}
		}
		else
		{
			str_format(aBuf, sizeof(aBuf), "> %s%s <", pName, aAmmo);
		}
	}

	// dont update, when we change between vanilla weapons, so that no "" is being sent to remove another broadcast, for example a money broadcast
	if(aBuf[0] || IsWeaponIndicator())
	{
		GetPlayer()->SendBroadcastHud(std::vector<std::string>{aBuf});
	}

	// dont update when vanilla weapon got triggered and we have new hud
	if(aBuf[0])
		m_LastWeaponIndTick = Server()->Tick();
}

bool CCharacter::CanDropWeapon(int Type)
{
	if(!g_Config.m_SvWeaponDrops)
		return false;

	if(m_LastWeaponDropTick + g_Config.m_SvWeaponDropsCooldown > Server()->Tick())
		return false;

	if(!CPickupDrop::ValidWeaponDrop(Type))
		return false;

	if(!Acc()->m_LoggedIn)
	{
		GetPlayer()->SendChat("You need to be logged in to drop weapons.");
		return false;
	}

	if(!m_Core.m_aWeapons[Type].m_Got)
		return false;

	if(GameServer()->m_ZoneManager.InMinigame(GetPlayer()->GetCid()))
		return false;

	return true;
}

void CCharacter::DropWeapon(int Type, vec2 Dir, bool Death)
{
	if(!CanDropWeapon(Type))
		return;

	for(CServerComponent *pComponent : GameServer()->m_vpComponents)
	{
		if(!pComponent->CanDropWeapon(this, Type))
			return;
	}

	int Lifetime = 300;
	if(Type <= WEAPON_GUN)
		Lifetime = 120;

	CPickupDrop *pPickup = new CPickupDrop(GameWorld(), MultiMapIdx(), GetPlayer()->GetCid(), m_Pos, Team(), m_TeleCheckpoint, Dir, Lifetime, Type);
	GetPlayer()->m_vPickupDrops.push_back(pPickup);
	m_LastWeaponDropTick = Server()->Tick();

	if(!Death)
	{
		GameServer()->CreateSound(m_Pos, SOUND_WEAPON_NOAMMO, TeamMask());
		GiveWeapon(Type, true);
	}
	if(Type >= NUM_WEAPONS)
		GetPlayer()->ClearBroadcast();

	for(int i = 0; i < NUM_EXTRA_WEAPONS; i++)
	{
		if(m_Core.m_aWeapons[i].m_Got)
		{
			SetActiveWeapon(i);
			return;
		}
		else
			SetActiveWeapon(WEAPON_NONE);
	}

	if(!Death)
		GameServer()->m_Quests.OnAllWeaponsDropped(GetPlayer()->GetCid()); // FoxNet
}

bool CCharacter::HasLineOfSight(vec2 Pos)
{
	vec2 tmp;
	return Collision()->IntersectLine(m_Pos, Pos, &tmp, &tmp) == 0;
}

void CCharacter::SetActiveWeapon(int ActiveWeap)
{
	m_Core.m_ActiveWeapon = ActiveWeap;
	UpdateWeaponIndicator();
}

vec2 CCharacter::GetSpecialPos()
{
	vec2 OffsetPos = vec2(0, 0);
	vec2 Pos = m_Pos;

	if(g_Config.m_SvTeeCursor)
	{
		m_Core.m_Reset = true;
		Pos = GetCursorPos();
	}

	if(GetPlayer()->m_Spazzing)
		OffsetPos = random_direction() * random_float(0, 44.0f + GetPlayer()->GetCid() / 16.0f);

	return Pos + OffsetPos;
}

vec2 CCharacter::GetPredictedPos(int SnappingClient, bool Pickup)
{
	vec2 Pos = GetPos();
	if(!g_Config.m_SvExperimentalPrediction)
		return Pos;

	float aPickup = 0.5f;
	float aLaser = 0.33f;
	if(Acc()->m_Configs.m_FastInputs)
	{
		float Amount = Acc()->m_Configs.m_FastInputAmount / 100.0f;
		aPickup += Amount;
		aLaser += Amount;
	}

	float Amp = (Pickup ? aPickup : aLaser);
	float AmpSpec = (Pickup ? 0.0f : 0.50f); // while spectating/other players

	if(GetPlayer()->GetCid() != SnappingClient)
		return Pos - GetVelocity() * AmpSpec;
	if(GetPlayer()->IsPaused() && GetPlayer()->GetCid() == SnappingClient)
		return Pos - GetVelocity() * AmpSpec;

	double Pred = GetPlayer()->GetClientPred();
	float dist = distance(Pos, m_PrevPos) * Amp;
	vec2 Dir = normalize(Pos - m_PrevPos);
	vec2 Offset = Dir * Pred * dist;

	return Pos + Offset;
}

CCollision *CCharacter::Collision()
{
	return GameServer()->Collision(MultiMapIdx());
}
