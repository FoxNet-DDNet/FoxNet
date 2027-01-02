// SPDX-FileCopyrightText: 2025-2026 qxdFox
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "component.h"
#include "cosmetics/dot_trail.h"
#include "cosmetics/epic_circle.h"
#include "cosmetics/halo.h"
#include "cosmetics/headitem.h"
#include "cosmetics/heart_hat.h"
#include "cosmetics/lissajous.h"
#include "cosmetics/lovely.h"
#include "cosmetics/pickup_pet.h"
#include "cosmetics/rotating_ball.h"
#include "cosmetics/pixel_pet.h"
#include "cosmetics/staff_ind.h"
#include "cosmetics/tesseract.h"
#include "entities/text/text.h"
#include "item_registry.h"

#include <base/log.h>
#include <base/math.h>
#include <base/str.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/gamecore.h>
#include <game/server/entities/character.h>
#include <game/server/foxnet/components/accounts/accounts.h>
#include <game/server/foxnet/components/shop.h>
#include <game/server/foxnet/cosmetics/firework.h>
#include <game/server/foxnet/entities/meteor.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>
#include <game/server/teams.h>
#include <game/teamscore.h>

#include <algorithm>
#include <cinttypes>
#include <cstdarg>
#include <cstdint>
#include <ctime>
#include <iterator>
#include <limits>
#include <random>
#include <string>
#include <vector>

CAccountSession *CPlayer::Acc() { return &GameServer()->m_aAccounts[m_ClientId]; }
CInventory *CPlayer::Inv() { return &Acc()->m_Inventory; }
CCosmetics *CPlayer::Cosmetics() { return &Acc()->m_Inventory.m_Cosmetics; }

bool CPlayer::CosmeticsHidden() const
{
	const IMinigame *pMinigame = GameServer()->m_ZoneManager.MinigameOf(m_ClientId);
	return pMinigame && pMinigame->HidesCosmetics(m_ClientId);
}

bool CPlayer::ShowsCosmetic(EItemType Type, int Owner)
{
	if(CosmeticsHidden())
		return false;
	if(Owner == m_ClientId)
		return true;

	const auto &Config = Acc()->m_Configs.m_Cosmetics;
	switch(Type)
	{
	case EItemType::Rainbow: return Config.m_ShowRainbow;
	case EItemType::Gun: return Config.m_ShowGuns;
	case EItemType::Indicator: return Config.m_ShowIndicators;
	case EItemType::Death: return Config.m_ShowDeaths;
	case EItemType::Trail: return Config.m_ShowTrails;
	case EItemType::Hat: return Config.m_ShowHats;
	case EItemType::Effect: return Config.m_ShowEffects;
	case EItemType::Pet: return Config.m_ShowPets;
	default: return false;
	}
}

void CPlayer::FoxNetPreTick()
{
	// Handle telekinesis before everything
	HandleTelekinesis();
}

bool CPlayer::IsRecentlyActive() const
{
	return m_LastPlaytime >= time_get() - time_freq() * g_Config.m_SvVoteVetoIdleTime;
}

void CPlayer::FoxNetTick()
{
	DelayedChatTick();

	if(!Acc()->m_LoggedIn && m_RetryAutoLogin)
	{
		constexpr int AutoLoginCooldown = round_to_int((int)SERVER_TICK_SPEED * 3); // 3 seconds cooldown between auto login attempts
		if(m_LastAutoLoginAttempt.has_value() && m_LastAutoLoginAttempt.value() + AutoLoginCooldown < Server()->Tick())
		{
			GameServer()->m_AccountManager.AutoLogin(GetCid());
			m_LastAutoLoginAttempt.reset();
		}
	}

	if(m_VoteActionDelay >= 0)
		m_VoteActionDelay--;

	LootBoxTick();

	RainbowTick();
	if(Server()->Tick() % (Server()->TickSpeed() * 5) == 0)
		ExpireItems();

	if(!m_Afk && IsRecentlyActive() && !m_Paused && m_Team != TEAM_SPECTATORS && !GameServer()->m_pController->IsGamePaused() &&
		!GameServer()->m_pController->Teams().IsPractice(GameServer()->GetDDRaceTeam(GetCid())))
		m_ActiveTicks++;

	if(m_Wager > Acc()->m_Money)
		m_Wager = -1; // Invalid bet, reset it

	if(Acc()->m_LoggedIn)
	{
		if(!IsAfk() && (Server()->Tick() - Acc()->m_LoginTick) % (Server()->TickSpeed() * 60) == 0 && Acc()->m_LoginTick != Server()->Tick())
		{
			GivePlaytime(1);
			GameServer()->m_Quests.AddProgress(GetCid(), EQuestType::PLAYTIME);
			int XP = 1;
			GiveXP(XP, "");
		}
	}
}

void CPlayer::LootBoxTick()
{
	// The item that the player will get is already in the inventory, this is just the animation
	if(!Acc()->m_LoggedIn)
		return;
	if(m_LootBoxData.m_Ticks == -1)
		return;
	if(!m_LootBoxData.m_pLootBox || !m_LootBoxData.m_pGotItem)
		return;

	char aBuf[256];
	if(m_LootBoxData.m_Ticks > 0)
	{
		m_LootBoxData.m_Ticks--;
	}
	else
	{
		// Final message
		const CItemConfig *pItem = m_LootBoxData.m_pGotItem;
		str_format(aBuf, sizeof(aBuf), "You got '%s' [%s] for %d days!",
			pItem->m_pName,
			StarsString(pItem->m_Stars).c_str(),
			m_LootBoxData.m_Days);

		SendBroadcast(aBuf);

		str_format(aBuf, sizeof(aBuf), "'%s' opened a %s and got %s for %d days!",
			Server()->ClientName(m_ClientId),
			m_LootBoxData.m_pLootBox->m_pName,
			pItem->m_pName,
			m_LootBoxData.m_Days);

		GameServer()->SendChat(-1, TEAM_ALL, aBuf);

		m_LootBoxData.m_Ticks = -1;
		return;
	}

	const int TicksLeft = std::max(m_LootBoxData.m_Ticks, 1);
	int Speed = std::clamp(LootBoxOpeningTicks / TicksLeft * 3, 1, 25); // The higher the ticks the slower the speed

	if(m_LootBoxData.m_Ticks % Speed != 0)
		return;

	EItemId ItemId = m_LootBoxData.m_pLootBox->m_Id;
	EItemRarity Rarity = m_LootBoxData.m_pLootBox->m_Rarity;
	bool IsExotic = ItemId == EItemId::LootCaseExotic;

	const CItemConfig *pItem = GameServer()->m_Shop.RandomItemByRarity(Rarity, IsExotic);
	if(!pItem)
		return;

	str_format(aBuf, sizeof(aBuf), "Opening %s\n[%s %s] %s",
		m_LootBoxData.m_pLootBox->m_pName,
		RarityToName(pItem->m_Rarity),
		StarsString(pItem->m_Stars).c_str(),
		pItem->m_pName);

	if(CCharacter *pChr = GetCharacter())
	{
		CClientMask Mask = pChr->TeamMask() & GameServer()->DistractionMask();
		Mask.set(m_ClientId);
		GameServer()->CreateDeath(pChr->GetPos(), m_ClientId, Mask);
		GameServer()->CreateSound(pChr->GetPos(), SOUND_WEAPON_SWITCH, Mask);
	}

	SendBroadcast(aBuf);
}

void CPlayer::ExpireItems()
{
	if(!Acc()->m_LoggedIn)
		return;
	int64_t Now = time(0);
	for(auto &Item : Inv()->m_Map)
	{
		CInventoryEntry &Entry = Item.second;
		if(Entry.m_ExpiresAt == ForeverDays) // || Entry.m_ExpiresAt == ForeverDays)
			continue;
		if(Entry.m_ExpiresAt <= Now)
		{
			const char *pName = Item.first.c_str();
			if(Entry.m_Value != 0)
			{
				const CItemConfig *pCfg = GameServer()->m_Shop.FindItem(pName);
				if(pCfg && pCfg->m_Remove)
					pCfg->m_Remove(*this, *pCfg, -1);
			}
			Entry = CInventoryEntry();
			SendChatFmt("Item '%s' has expired!", pName);
			GameServer()->m_AccountManager.RemoveItem(Acc()->m_aUsername, pName);
		}
	}
}
void CPlayer::FoxNetReset()
{
	m_LastAutoLoginAttempt.reset();
	m_RetryAutoLogin = false;

	m_vReceivedConditionals.clear();

	m_MultiMapIndex = DefaultMapIndex;
	m_LastReport = Server()->Tick();

	m_AccLoginAttempts = 0;
	m_AccRegisters = 0;
	m_LoginPending = false;

	m_IncludeServerInfo = true;
	if(Server()->DebugDummy(GetCid()))
		m_IncludeServerInfo = false;

	m_ExtraPing = false;
	m_Vanish = false;
	m_IgnoreGamelayer = false;
	m_TelekinesisImmunity = false;

	m_Obfuscated = false;
	m_SpiderHook = false;
	m_Spazzing = false;

	m_LastMotd = 0;

	Repredict(10); // Default PredMargin set by DDNet Client

	if(!Acc()->m_LoggedIn)
		Acc()->m_Inventory = CInventory();
	m_vPickupDrops.clear();

	if(GameServer()->m_apPersistentData[GetCid()])
	{
		GameServer()->m_apPersistentData[GetCid()]->Load(this);
		delete GameServer()->m_apPersistentData[GetCid()];
		GameServer()->m_apPersistentData[GetCid()] = nullptr;
	}
	if(Acc()->m_LoggedIn)
	{
		Inv()->m_Cosmetics.Reset();
		for(const auto &[ItemName, Entry] : Inv()->m_Map)
		{
			if(Entry.m_Value <= 0)
				continue;
			const CItemConfig *pCfg = GameServer()->m_Shop.FindItem(ItemName.c_str());
			if(!pCfg || !HasFlag(pCfg->m_Flags, EItemFlag::Equippable) || !pCfg->m_Apply)
				continue;
			pCfg->m_Apply(*this, *pCfg, Entry.m_Value);
		}
	}
	else
		GameServer()->m_AccountManager.ForceLogin(GetCid(), Acc()->m_aUsername, true, true);
}

void CPlayer::GivePlaytime(int64_t Amount)
{
	if(!Acc()->m_LoggedIn)
		return;

	Acc()->m_Playtime += Amount;

	auto GivePlayerMoney = [this](int64_t Money) {
		SendChatFmt("+%s for %" PRId64 " Hours of Playtime!", FormatMoney(Money).c_str(), int64_t(Acc()->m_Playtime / 60));
		GiveMoney(Money, false);
	};

	const int64_t Playtime = Acc()->m_Playtime;

	if(Playtime % 60 == 0)
	{
		const int64_t PlaytimeHours = Playtime / 60;

		if(PlaytimeHours % 500 == 0)
			GivePlayerMoney(1250000);
		else if(PlaytimeHours % 250 == 0)
			GivePlayerMoney(250000);
		else if(PlaytimeHours % 100 == 0)
			GivePlayerMoney(125000);
		else if(PlaytimeHours % 50 == 0)
			GivePlayerMoney(75000);
		else if(PlaytimeHours % 25 == 0)
			GivePlayerMoney(25000);
		else if(PlaytimeHours % 10 == 0)
			GivePlayerMoney(10000);
		else
			GivePlayerMoney(1000);
	}
}

void CPlayer::GiveXP(int64_t Amount, const char *pMessage, bool Multiplier)
{
	if(!Acc()->m_LoggedIn)
		return;

	if(Multiplier)
		Amount = (int64_t)(Amount * StatMultiplier());

	Acc()->m_XP += Amount;

	if(pMessage[0])
		SendChatFmt("+%" PRId64 " XP %s", Amount, pMessage);

	CheckLevelUp();
}

bool CPlayer::CheckLevelUp(bool Silent)
{
	bool LeveledUp = false;

	// Level up as long as we have enough XP for the current level
	while(true)
	{
		const int NeededXp = GameServer()->m_AccountManager.NeededXP((int)Acc()->m_Level);
		if(Acc()->m_XP < NeededXp)
			break;

		Acc()->m_Level++;
		Acc()->m_XP -= NeededXp;

		GiveMoney(std::max<int64_t>(g_Config.m_SvLevelUpMoney, NeededXp * 8), false);
		LeveledUp = true;

		class CReward
		{
		public:
			int m_MinMoney = 1000;
			int m_MaxMoney = 10000;
			int m_ItemCount = 1;
			std::vector<EItemRarity> m_AllowedRarities = {EItemRarity::Common};

			CReward(int MinMoney, int MaxMoney, int ItemCount, const std::vector<EItemRarity> &AllowedRarities) :
				m_MinMoney(MinMoney), m_MaxMoney(MaxMoney), m_ItemCount(ItemCount), m_AllowedRarities(AllowedRarities) {}
			CReward() = default;
		};

		auto NewRewardMail = [this](CReward Reward) {
			char aCmd[512] = "";
			char aCmdName[512] = "";
			char aSubject[128] = "";
			char aMessage[128] = "";

			std::vector<CRewardItem> vRewardItems = GameServer()->m_AccountManager.PickRandomRewardItems(Reward.m_AllowedRarities, Reward.m_ItemCount);

			if(!vRewardItems.empty())
			{
				std::uniform_int_distribution<int> MoneyDis(Reward.m_MinMoney / 100, Reward.m_MaxMoney / 100);
				int MoneyReward = MoneyDis(Rng()) * 100;

				str_copy(aCmd, "");
				str_copy(aCmdName, "");
				for(const CRewardItem &RewardItem : vRewardItems)
					CAccounts::AppendRewardItem(RewardItem, aCmd, sizeof(aCmd), aCmdName, sizeof(aCmdName));
				char aMoneyCmd[128];
				str_format(aMoneyCmd, sizeof(aMoneyCmd), "give_money %s %d", "%d", MoneyReward);
				str_append(aCmd, aMoneyCmd, sizeof(aCmd));
				char aMoneyCmdName[128];
				str_format(aMoneyCmdName, sizeof(aMoneyCmdName), "%s", FormatMoney(MoneyReward).c_str());
				str_append(aCmdName, aMoneyCmdName, sizeof(aCmdName));

				str_format(aSubject, sizeof(aSubject), "Level %" PRId64 " Reward!", Acc()->m_Level);
				str_format(aMessage, sizeof(aMessage), "You have been given %d random Item%s and some Money!", Reward.m_ItemCount, Reward.m_ItemCount > 1 ? "s" : "");
				GameServer()->m_AccountManager.NewMail(m_ClientId, aSubject, aMessage, aCmdName, aCmd);
			}
		};

		if(Acc()->m_Level == 5)
		{
			NewRewardMail(CReward(1000, 5000, 1, {EItemRarity::Common}));
		}
		else if(Acc()->m_Level % 500 == 0)
		{
			NewRewardMail(CReward(250000, 750000, 6, {
									 EItemRarity::Epic,
									 EItemRarity::Mythic,
									 EItemRarity::Legendary,
								 }));
		}
		else if(Acc()->m_Level % 250 == 0)
		{
			NewRewardMail(CReward(125000, 250000, 6, {
									 EItemRarity::Rare,
									 EItemRarity::Epic,
									 EItemRarity::Mythic,
									 EItemRarity::Legendary,
								 }));
		}
		else if(Acc()->m_Level % 100 == 0)
		{
			NewRewardMail(CReward(75000, 150000, 4, {
									EItemRarity::Common,
									EItemRarity::Uncommon,
									EItemRarity::Rare,
									EItemRarity::Epic,
									EItemRarity::Mythic,
								}));
		}
		else if(Acc()->m_Level % 50 == 0)
		{
			NewRewardMail(CReward(10000, 75000, 3, {EItemRarity::Common, EItemRarity::Uncommon, EItemRarity::Rare, EItemRarity::Epic}));
		}
		else if(Acc()->m_Level % 10 == 0)
		{
			NewRewardMail(CReward(5000, 10000, 2, {EItemRarity::Common, EItemRarity::Uncommon, EItemRarity::Rare}));
		}
	}

	if(LeveledUp && !Silent)
	{
		SendChatFmt("You are now level %" PRId64 "!", Acc()->m_Level);

		for(int ClientId = 0; ClientId < Server()->MaxClients(); ClientId++)
		{
			CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
			if(pPlayer && ClientId != m_ClientId)
			{
				pPlayer->SendChatFmt("'%s' leveled up to level %" PRId64 "!", Server()->ClientName(m_ClientId), Acc()->m_Level);
			}
		}

		GameServer()->m_AccountManager.SaveAccountsInfo(m_ClientId, *Acc());

		if(GetCharacter())
			GameServer()->CreateBirthdayEffect(GetCharacter()->GetPos(), GetCharacter()->TeamMask() & GameServer()->DistractionMask());
	}

	return LeveledUp;
}

void CPlayer::GiveMoney(int64_t Amount, bool Multiplier, bool Silent, bool Distracting)
{
	if(!Acc()->m_LoggedIn)
		return;

	if(Multiplier)
		Amount = (int64_t)(Amount * StatMultiplier());

	const int64_t OldMoney = Acc()->m_Money;
	int64_t NewMoney = OldMoney;
	if(Amount >= 0)
		NewMoney = std::min<int64_t>(std::numeric_limits<int64_t>::max() - OldMoney, Amount) + OldMoney;
	else
		NewMoney = std::max<int64_t>(0, OldMoney + Amount);

	// Apply to the cached balance right away so the feedback is immediate. The
	// database owns the real value and corrects this in the callback.
	Acc()->m_Money = NewMoney;
	const int64_t AppliedAmount = NewMoney - OldMoney;

	const char PlusMinus = AppliedAmount >= 0 ? '+' : '-';

	CCharacter *pChr = GetCharacter();
	if(pChr && !Silent && AppliedAmount != 0)
	{
		const vec2 Pos = pChr->m_Pos + vec2(0, -74);
		char aText[24];
		str_format(aText, sizeof(aText), "%c%" PRId64, PlusMinus, AppliedAmount >= 0 ? AppliedAmount : -AppliedAmount);
		CProjectileText *pText = new CProjectileText(pChr->GameWorld(), MultiMapIdx(), GetCid(), Pos, 100, aText, WEAPON_HAMMER); // NOLINT(clang-analyzer-unix.Malloc)
		if(Distracting)
			pText->m_Mask &= GameServer()->DistractionMask();
		pChr->SetEmote(AppliedAmount >= 0 ? EMOTE_HAPPY : EMOTE_PAIN, Server()->Tick() + 75);
	}

	if(Amount != 0)
		GameServer()->m_AccountManager.ApplyMoneyDelta(m_ClientId, Amount, false, nullptr);
}

void CPlayer::TrySpendMoney(int64_t Amount, std::function<void(bool Ok)> &&Cb)
{
	if(!Acc()->m_LoggedIn || Amount <= 0)
	{
		if(Cb)
			Cb(false);
		return;
	}

	// The database decides whether the balance covers this, so there is no
	// window between checking and debiting.
	GameServer()->m_AccountManager.ApplyMoneyDelta(m_ClientId, -Amount, true,
		[Callback = std::move(Cb)](bool DbSuccess, bool Applied, int64_t) mutable {
			if(Callback)
				Callback(DbSuccess && Applied);
		});
}

void CPlayer::PayMoney(CPlayer *pReceiver, int64_t Amount)
{
	if(!Acc()->m_LoggedIn || !pReceiver || !pReceiver->Acc()->m_LoggedIn)
		return;
	if(Amount <= 0)
		return;

	if(!CanUseMoney())
	{
		SendChat("You can't use money right now");
		return;
	}

	if(Acc()->m_Level < g_Config.m_SvPayMinLevel)
	{
		SendChatFmt("You need to be at least level %d to do transactions.", g_Config.m_SvPayMinLevel);
		return;
	}

	if(pReceiver->Acc()->m_Level < g_Config.m_SvPayMinLevel)
	{
		SendChatFmt("'%s' needs to be at least level %d.", Server()->ClientName(pReceiver->GetCid()), g_Config.m_SvPayMinLevel);
		return;
	}
	// The cached balance is only a hint here. The transfer itself debits with a
	// condition, so the database refuses an overdraw even if this passes.
	if(Acc()->m_Money < Amount)
	{
		SendChat("You don't have enough money to do this transaction.");
		return;
	}

	// Both halves move in one database transaction, and the cooldown lives on
	// the account, so rejoining no longer clears it.
	GameServer()->m_AccountManager.PayMoney(m_ClientId, pReceiver->GetCid(), Amount);
}

int64_t CPlayer::GetDiscountedPrice(int64_t Price)
{
	int Discount = 0; // Percent

	if(OwnsItem(EItemId::VIP))
		Discount += 5;
	if(OwnsItem(EItemId::MVP))
		Discount += 15;

	return Price * (100 - Discount) / 100;
}

bool CPlayer::CanUseMoney()
{
	if(!Acc()->m_LoggedIn)
		return false;
	return GameServer()->m_ZoneManager.CanUseMoney(this);
}

bool CPlayer::OwnsItem(const char *pItemName)
{
	if(!Acc()->m_LoggedIn)
		return false;

	return Acc()->m_Inventory.Owns(pItemName);
}

bool CPlayer::OwnsItem(EItemId ItemId)
{
	if(!Acc()->m_LoggedIn)
		return false;

	const CItemConfig *pCfg = GameServer()->m_Shop.Registry().FindById(ItemId);
	return pCfg && Acc()->m_Inventory.Owns(pCfg->m_pName);
}

bool CPlayer::ItemEnabled(const char *pItemName)
{
	if(!Acc()->m_LoggedIn)
		return false;
	auto It = Inv()->m_Map.find(std::string(pItemName));
	return It != Inv()->m_Map.end() && It->second.m_Value != 0;
}

bool CPlayer::ReachedItemLimit(const CItemConfig *pCfg)
{
	if(Server()->GetAuthedState(GetCid()) >= AUTHED_MOD || !pCfg)
		return false;
	int Amount = 0;
	for(const auto &Item : GameServer()->m_Shop.Registry().Map())
	{
		const CItemConfig &Other = Item.second;

		const auto &Mit = Inv()->m_Map.find(Other.m_pName);

		if(Mit == Inv()->m_Map.end())
			continue;

		if(Item.second.m_Id == EItemId::MaxCosmeticsUpgrade)
			Amount -= Mit->second.m_Quantity;

		if(HasFlag(Other.m_Flags, EItemFlag::Upgrade))
			continue; // Upgrades aren't cosmetics

		if(Other.m_Group != EExclusiveGroup::None && Other.m_Group == pCfg->m_Group)
			continue;
		if(!HasFlag(Other.m_Flags, EItemFlag::Equippable))
			continue;
		if(pCfg == &Other)
			continue;

		if(Mit->second.m_Value > 0)
			Amount++;
	}

	return Amount >= g_Config.m_SvCosmeticLimit;
}

void CPlayer::UnequipExclusiveGroup(EExclusiveGroup Group, const CItemConfig *pExcept)
{
	if(Group == EExclusiveGroup::None)
		return;

	// Iterate all items that belong to the same exclusive group
	GameServer()->m_Shop.Registry().ForEachInGroup(Group, [&](const CItemConfig &Other) {
		if(pExcept && &Other == pExcept)
			return;
		auto It = Inv()->m_Map.find(Other.m_pName);
		if(It == Inv()->m_Map.end())
			return;
		CInventoryEntry &Entry = It->second;
		if(Entry.m_Value <= 0)
			return;
		if(Other.m_Remove)
			Other.m_Remove(*this, Other, -1);
		Entry.m_Value = 0;
	});
}

bool CPlayer::UseItem(const char *pName, int OverrideValue, bool Force)
{
	const CItemConfig *pCfg = GameServer()->m_Shop.Registry().FindByName(pName);
	return UseItem(pCfg, OverrideValue, Force);
}

bool CPlayer::UseItem(const CItemConfig *pCfg, int OverrideValue, bool Force)
{
	if(!pCfg)
		return false;
	if(!Acc()->m_LoggedIn && !Force)
		return false;

	const bool Owned = Force || OwnsItem(pCfg->m_pName);

	// Consumables (loot cases)
	if(HasFlag(pCfg->m_Flags, EItemFlag::LootCase))
	{
		if(!Owned)
		{
			SendChatFmt("You don't own '%s'. Buy it in the shop first.", pCfg->m_pName);
			return false;
		}
		return OpenLootCase(*pCfg);
	}

	if(!HasFlag(pCfg->m_Flags, EItemFlag::Consumable) && !HasFlag(pCfg->m_Flags, EItemFlag::Equippable))
		return false;

	auto It = Inv()->m_Map.find(pCfg->m_pName);
	const bool CurrentlyEquipped = It != Inv()->m_Map.end() && It->second.m_Value != 0;

	int Equip = OverrideValue >= 0 ? OverrideValue : !CurrentlyEquipped;

	if(!Owned && Equip != 0)
	{
		SendChatFmt("You don't own '%s'. Buy it in the shop first.", pCfg->m_pName);
		return false;
	}
	if(It == Inv()->m_Map.end() && Equip == 0) // nothing to unequip
		return false;

	CInventoryEntry &Entry = Inv()->Entry(pCfg->m_pName);

	const bool IsUpgrade = HasFlag(pCfg->m_Flags, EItemFlag::Upgrade); // Upgrades aren't cosmetics

	if(!IsUpgrade && ReachedItemLimit(pCfg) && Equip != 0 && !Force)
	{
		SendChat("You have reached the limit of equipped cosmetics. Unequip some other items first.");
		return false;
	}

	if(Equip != 0 && pCfg->m_Group != EExclusiveGroup::None)
	{
		if(!CurrentlyEquipped)
			UnequipExclusiveGroup(pCfg->m_Group, pCfg);
	}

	if(Equip != 0)
	{
		if(pCfg->m_Apply)
			pCfg->m_Apply(*this, *pCfg, OverrideValue);
		Entry.m_Value = Equip;
	}
	else
	{
		if(CurrentlyEquipped && pCfg->m_Remove)
			pCfg->m_Remove(*this, *pCfg, OverrideValue);
		Entry.m_Value = 0;
	}
	return true;
}

bool CPlayer::OpenLootCase(const CItemConfig &CaseCfg)
{
	if(!Acc()->m_LoggedIn)
		return false;
	if(m_LootBoxData.m_Ticks > 0)
	{
		SendChat("You are already opening a loot case!");
		return false;
	}

	if(GetTeam() == TEAM_SPECTATORS)
	{
		SendChat("You can't open loot cases while spectating.");
		return false;
	}

	const EItemRarity CaseRarity = CaseCfg.m_Rarity;
	const bool AllowAny = CaseCfg.m_Id == EItemId::LootCaseExotic;

	std::vector<const CItemConfig *> vCandidates;
	int MaxStars = 1;
	for(const auto &Item : GameServer()->m_Shop.Registry().Map())
	{
		const CItemConfig &Other = Item.second;
		if(HasFlag(Other.m_Flags, EItemFlag::LootCase))
			continue;
		// only currently buyable items can drop
		if(!GameServer()->m_Shop.ItemBuyable(Other))
			continue;

		if(!AllowAny && Other.m_Rarity != CaseRarity)
			continue;

		vCandidates.push_back(&Item.second); // pointer to registry-owned item
		MaxStars = std::max(MaxStars, Other.m_Stars);
	}
	if(vCandidates.empty())
		return false;

	std::vector<EItemRarity> RarityLevels;
	RarityLevels.reserve(vCandidates.size());
	for(const CItemConfig *pIt : vCandidates)
	{
		EItemRarity r = pIt->m_Rarity;
		if(std::find(RarityLevels.begin(), RarityLevels.end(), r) == RarityLevels.end())
			RarityLevels.push_back(r);
	}
	std::sort(RarityLevels.begin(), RarityLevels.end());
	const int LastIdx = (int)RarityLevels.size() - 1;
	const int EpicIdx = std::min(2, LastIdx);
	const int MythicIdx = std::min(3, LastIdx);

	auto RarityFactor = [&](EItemRarity r) -> int {
		if(!AllowAny)
			return 1;

		int Idx = 0;
		for(size_t i = 0; i < RarityLevels.size(); i++)
		{
			if(RarityLevels[i] == r)
			{
				Idx = (int)i;
				break;
			}
		}
		if(Idx == EpicIdx || Idx == MythicIdx)
			return 5;
		if(Idx == LastIdx)
			return 3;
		if(Idx == 1)
			return 2;
		return 1;
	};

	std::vector<int> ItemWeights;
	ItemWeights.reserve(vCandidates.size());
	int TotalWeight = 0;
	for(const CItemConfig *pIt : vCandidates)
	{
		const int Base = (MaxStars - pIt->m_Stars + 1);
		int W = Base * RarityFactor(pIt->m_Rarity);
		if(W < 1)
			W = 1;
		ItemWeights.push_back(W);
		TotalWeight += W;
	}

	std::random_device Rd;
	std::uniform_int_distribution<int> DistItem(1, std::max(TotalWeight, 1));
	int Pick = DistItem(Rd);

	const CItemConfig *pSelectedItem = nullptr;
	for(size_t i = 0; i < vCandidates.size(); i++)
	{
		if(Pick <= ItemWeights[i])
		{
			pSelectedItem = vCandidates[i];
			break;
		}
		Pick -= ItemWeights[i];
	}
	if(!pSelectedItem)
		return false;

	auto It = Inv()->m_Map.find(CaseCfg.m_pName);
	if(It == Inv()->m_Map.end() || It->second.m_Quantity <= 0)
	{
		SendChat("You don't own this loot case.");
		return false;
	}
	It->second.m_Quantity = std::max(0, It->second.m_Quantity - 1);

	struct SDayWeight
	{
		int m_Days;
		int m_Weight;
	};
	const SDayWeight aDayTable[] = {
		{14, 50},
		{30, 35},
		{7, 10},
		{50, 5},
	};
	int DayTotal = 0;
	for(const auto &d : aDayTable)
		DayTotal += d.m_Weight;
	std::uniform_int_distribution<int> DistDay(1, std::max(DayTotal, 1));
	int DayPick = DistDay(Rd);
	int RewardDays = 14;
	for(const auto &d : aDayTable)
	{
		if(DayPick <= d.m_Weight)
		{
			RewardDays = d.m_Days;
			break;
		}
		DayPick -= d.m_Weight;
	}
	GameServer()->m_Shop.GiveItem(this, pSelectedItem, RewardDays, "Loot Case");

	m_LootBoxData.m_pLootBox = &CaseCfg;
	m_LootBoxData.m_pGotItem = pSelectedItem;
	m_LootBoxData.m_Ticks = LootBoxOpeningTicks;
	m_LootBoxData.m_Days = RewardDays;

	return true;
}

void CPlayer::RainbowTick()
{
	if(!GetCharacter() || (!Cosmetics()->m_RainbowBody && !Cosmetics()->m_RainbowFeet && GetCharacter()->GetPowerHooked() != HOOKTYPE_RAINBOW))
		return;

	if(Cosmetics()->m_RainbowSpeed < 1)
		Cosmetics()->m_RainbowSpeed = 1;

	if(Server()->Tick() % 2 == 1)
		m_RainbowColor = (m_RainbowColor + Cosmetics()->m_RainbowSpeed) % 256;
}

void CPlayer::OverrideSnap(int SnappingClient, CNetObj_ClientInfo &ClientInfo)
{
	OverrideName(SnappingClient, ClientInfo);
	RainbowSnap(SnappingClient, ClientInfo);

	if(g_Config.m_SvForceSkin[0])
		StrToInts(ClientInfo.m_aSkin, std::size(ClientInfo.m_aSkin), g_Config.m_SvForceSkin);
}

void CPlayer::RainbowSnap(int SnappingClient, CNetObj_ClientInfo &ClientInfo)
{
	if(!GetCharacter() || (!Cosmetics()->m_RainbowBody && !Cosmetics()->m_RainbowFeet && GetCharacter()->GetPowerHooked() != HOOKTYPE_RAINBOW))
		return;

	if(GetCharacter()->GetPowerHooked() == HOOKTYPE_RAINBOW)
		GetCharacter()->m_IsRainbowHooked = true;

	int BaseColor = m_RainbowColor * 0x010000;
	int Color = 0xff32;

	bool RainbowHooked = GetCharacter()->m_IsRainbowHooked;
	CPlayer *pSnapPlayer = GameServer()->m_apPlayers[SnappingClient];

	// only send rainbow updates to people close to you, to reduce network traffic
	if(pSnapPlayer && !GetCharacter()->NetworkClipped(SnappingClient))
	{
		if(pSnapPlayer->ShowsCosmetic(EItemType::Rainbow, GetCid()))
		{
			ClientInfo.m_UseCustomColor = 1;
			if(Cosmetics()->m_RainbowBody)
				ClientInfo.m_ColorBody = BaseColor + Color;
			if(Cosmetics()->m_RainbowFeet)
				ClientInfo.m_ColorFeet = BaseColor + Color;
		}

		if(pSnapPlayer->ShowsCosmetic(EItemType::Rainbow, GetCharacter()->m_PowerHookedId))
		{
			if(RainbowHooked)
			{
				ClientInfo.m_UseCustomColor = 1;
				ClientInfo.m_ColorBody = BaseColor + Color;
				ClientInfo.m_ColorFeet = BaseColor + Color;
			}
		}
	}
}

void CPlayer::UpdateScoreboardState()
{
	if(!(m_PlayerFlags & PLAYERFLAG_SCOREBOARD))
	{
		m_ScoreboardOpenTick = -1;
		if(m_PlayerFlags & PLAYERFLAG_PLAYING)
			m_ScoreboardFlagReliable = true;
	}
	else if(m_ScoreboardOpenTick < 0)
	{
		m_ScoreboardOpenTick = Server()->Tick();
	}
}

bool CPlayer::HasDelayedChat(int NamedId) const
{
	return std::any_of(m_vDelayedChats.begin(), m_vDelayedChats.end(), [&](const CDelayedChat &Chat) { return Chat.m_NamedId == NamedId; });
}

bool CPlayer::DelayCaptainChat(int Mode, int ClientId, int TargetId, const char *pText, int Flags)
{
	const int NamedId = Mode == (int)protocol7::NUM_CHATS + TEAM_WHISPER_SEND ? TargetId : ClientId;
	if(NamedId < 0 || !ScoreboardOpen() || !GameServer()->m_pController->Teams().IsCaptain(NamedId))
		return false;

	m_vDelayedChats.push_back({Mode, ClientId, TargetId, NamedId, Flags, Server()->Tick(), false, pText});
	return true;
}

void CPlayer::SendDelayedChat(CDelayedChat &Chat)
{
	if(Chat.m_Sent)
		return;
	Chat.m_Sent = true;

	protocol7::CNetMsg_Sv_Chat Msg;
	Msg.m_Mode = Chat.m_Mode;
	Msg.m_ClientId = Chat.m_ClientId;
	Msg.m_TargetId = Chat.m_TargetId;
	Msg.m_pMessage = Chat.m_Text.c_str();
	Server()->SendPackMsgTranslateChat(&Msg, Chat.m_Flags, m_ClientId);
}

void CPlayer::DelayedChatTick()
{
	constexpr int SendDelay = SERVER_TICK_SPEED / 5;
	constexpr int RestoreNameTicks = SERVER_TICK_SPEED / 2;

	for(CDelayedChat &Chat : m_vDelayedChats)
	{
		if(Server()->Tick() >= Chat.m_Tick + SendDelay)
			SendDelayedChat(Chat);
	}
	std::erase_if(m_vDelayedChats, [&](const CDelayedChat &Chat) { return Server()->Tick() >= Chat.m_Tick + RestoreNameTicks; });
}

void CPlayer::FlushDelayedChats(int ClientId)
{
	for(CDelayedChat &Chat : m_vDelayedChats)
	{
		if(Chat.m_ClientId == ClientId || Chat.m_TargetId == ClientId)
			SendDelayedChat(Chat);
	}
	std::erase_if(m_vDelayedChats, [&](const CDelayedChat &Chat) { return Chat.m_ClientId == ClientId || Chat.m_TargetId == ClientId; });
}

// Skips leading [CAPTAIN] tags, including lookalikes
static const char *SkipCaptainTag(const char *pName)
{
	const char *pResult = str_utf8_skip_whitespaces(pName);
	int End = 0;
	while(pResult[End] != '\0')
	{
		End = str_utf8_forward(pResult, End);

		char aPrefix[MAX_NAME_LENGTH];
		str_truncate(aPrefix, sizeof(aPrefix), pResult, End);
		char aLower[MAX_NAME_LENGTH];
		str_utf8_tolower(aPrefix, aLower, sizeof(aLower));

		if(str_utf8_comp_confusable(aPrefix, "[CAPTAIN]") == 0 || str_utf8_comp_confusable(aLower, "[captain]") == 0)
		{
			pResult = str_utf8_skip_whitespaces(pResult + End);
			End = 0;
			pName = pResult;
		}
	}
	return pName[0] != '\0' ? pName : "nameless tee";
}

void CPlayer::OverrideName(int SnappingClient, CNetObj_ClientInfo &ClientInfo)
{
	if(m_Obfuscated)
	{
		constexpr int MaxBytes = sizeof(ClientInfo.m_aName);
		std::string ObfStr = RandomUnicode(MaxBytes / 3);
		if(ObfStr.size() >= MaxBytes)
			ObfStr.resize(MaxBytes - 1);
		const char *pObf = ObfStr.c_str();

		StrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), pObf);
		StrToInts(ClientInfo.m_aClan, std::size(ClientInfo.m_aClan), " ");
		return;
	}

	CCharacter *pChr = GetCharacter();
	if(pChr && pChr->m_InSnake)
	{
		StrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), " ");
		StrToInts(ClientInfo.m_aClan, std::size(ClientInfo.m_aClan), " ");
		return;
	}

	auto DoCaseShift = [](int64_t Tick, char *pBuffer, int BufferSize, const char *pName) {
		str_copy(pBuffer, pName, BufferSize);
		const int NameLength = str_length(pBuffer);
		if(NameLength <= 2) // too short anyways
			return;

		const int TicksPerLetter = 4;
		const int LetterIndex = (Tick / TicksPerLetter) % NameLength;
		const char Letter = pBuffer[LetterIndex];
		if(Letter >= 'A' && Letter <= 'Z')
			pBuffer[LetterIndex] = str_lowercase(Letter);
		else
			pBuffer[LetterIndex] = str_uppercase(Letter);
	};

	auto DoNameShift = [](int64_t Tick, char *pBuffer, int BufferSize, const char *pName, int Amount) {
		if(Amount <= 0)
		{
			str_copy(pBuffer, pName, BufferSize);
			return;
		}
		const float a = float(Tick % 50) / 50;

		const int Phase = int(a * (4 * Amount));
		const int HalfPhase = Phase % (2 * Amount);
		const int Spaces = HalfPhase < Amount ? HalfPhase + 1 : 2 * Amount - HalfPhase - 1;
		const bool ShiftRight = Phase < 2 * Amount;

		str_copy(pBuffer, "", BufferSize);
		if(ShiftRight)
		{
			for(int i = 0; i < Spaces; i++)
				str_append(pBuffer, " ", BufferSize);
		}
		str_append(pBuffer, pName, BufferSize);
		if(!ShiftRight)
		{
			for(int i = 0; i < Spaces; i++)
				str_append(pBuffer, " ", BufferSize);
		}
	};

	// Scrolls a name that is too long for the buffer, pausing at both ends
	auto DoNameScroll = [](int Tick, char *pBuffer, int BufferSize, const char *pName) {
		const int PauseTicks = SERVER_TICK_SPEED;
		const int TicksPerStep = SERVER_TICK_SPEED / 5;

		int NumSteps = 0;
		for(int Offset = 0; str_length(pName + Offset) >= BufferSize; Offset = str_utf8_forward(pName, Offset))
			NumSteps++;

		const int HalfPeriod = PauseTicks + NumSteps * TicksPerStep;
		const int Phase = Tick % (2 * HalfPeriod);
		const int Progress = std::max(0, Phase % HalfPeriod - PauseTicks) / TicksPerStep;
		const int Step = Phase < HalfPeriod ? Progress : NumSteps - Progress;

		int Offset = 0;
		for(int i = 0; i < Step; i++)
			Offset = str_utf8_forward(pName, Offset);
		str_copy(pBuffer, pName + Offset, BufferSize);
	};

	const CPlayer *pSnapPlayer = SnappingClient >= 0 ? GameServer()->m_apPlayers[SnappingClient] : nullptr;
	if(Cosmetics()->m_NameEffect != ENameEffect::None && !(pSnapPlayer && pSnapPlayer->CosmeticsHidden()))
	{
		const char *pName = Server()->ClientName(m_ClientId);
		int64_t Tick = (int64_t)Server()->Tick() - m_JoinTick;
		const int MaxSpaces = (MAX_NAME_LENGTH - str_length(pName)) - 1;

		char aName[MAX_NAME_LENGTH] = "";

		switch(Cosmetics()->m_NameEffect)
		{
		case ENameEffect::SpaceShift:
		{
			DoNameShift(Tick, aName, sizeof(aName), pName, MaxSpaces);
			break;
		}

		case ENameEffect::CaseShift:
		{
			DoCaseShift(Tick, aName, sizeof(aName), pName);
			break;
		}

		case ENameEffect::SpaceCaseShift:
		{
			DoCaseShift(Tick, aName, sizeof(aName), pName);

			char aNameCopy[MAX_NAME_LENGTH];
			str_copy(aNameCopy, aName);

			DoNameShift(Tick, aName, sizeof(aName), aNameCopy, MaxSpaces);
			break;
		}

		default:
			break;
		}

		if(aName[0] != '\0')
			StrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), aName);
	}

	if(Cosmetics()->m_NameEffect == ENameEffect::CaseShift)
	{
	}

	const CGameTeams &Teams = GameServer()->m_pController->Teams();
	if(pSnapPlayer && pSnapPlayer->ScoreboardOpen() && !pSnapPlayer->HasDelayedChat(m_ClientId) &&
		Teams.HasCaptain(GameServer()->GetDDRaceTeam(m_ClientId)))
	{
		const char *pRealName = Server()->ClientName(m_ClientId);
		const char *pName = SkipCaptainTag(pRealName);
		if(Teams.IsCaptain(m_ClientId))
		{
			char aCaptainName[32];
			str_format(aCaptainName, sizeof(aCaptainName), "[CAPTAIN] %s", pName);

			char aName[MAX_NAME_LENGTH];
			DoNameScroll(Server()->Tick() - pSnapPlayer->m_ScoreboardOpenTick, aName, sizeof(aName), aCaptainName);
			StrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), aName);
		}
		else if(pName != pRealName)
		{
			StrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), pName);
		}
	}
}

void CPlayer::SetRainbowBody(bool Active)
{
	Cosmetics()->m_RainbowBody = Active;
}

void CPlayer::SetRainbowFeet(bool Active)
{
	Cosmetics()->m_RainbowFeet = Active;
}

void CPlayer::SetSparkle(bool Active)
{
	Cosmetics()->m_Sparkle = Active;
}

void CPlayer::SetInverseAim(bool Active)
{
	Cosmetics()->m_InverseAim = Active;
}

void CPlayer::SetBloody(bool Active)
{
	Cosmetics()->m_Bloody = Active;
	Cosmetics()->m_StrongBloody = false;
}

// NOLINTBEGIN(clang-analyzer-unix.Malloc)
void CPlayer::SetRotatingBall(bool Active)
{
	if(Cosmetics()->m_RotatingBall == Active)
		return;
	Cosmetics()->m_RotatingBall = Active;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_RotatingBall && !HasCosmeticEntity(CGameWorld::ENTTYPE_ROTATING_BALL))
		new CRotatingBall(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetEpicCircle(bool Active)
{
	if(Cosmetics()->m_EpicCircle == Active)
		return;
	Cosmetics()->m_EpicCircle = Active;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_EpicCircle && !HasCosmeticEntity(CGameWorld::ENTTYPE_EPIC_CIRCLE))
		new CEpicCircle(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetLovely(bool Active)
{
	if(Cosmetics()->m_Lovely == Active)
		return;
	Cosmetics()->m_Lovely = Active;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_Lovely && !HasCosmeticEntity(CGameWorld::ENTTYPE_LOVELY))
		new CLovely(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetTrail(int Type)
{
	if(Cosmetics()->m_Trail == Type)
		return;
	Cosmetics()->m_Trail = Type;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_Trail == TRAILTYPE_DOT && !HasCosmeticEntity(CGameWorld::ENTTYPE_DOT_TRAIL))
		new CDotTrail(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetStaffInd(bool Active)
{
	if(Cosmetics()->m_StaffInd == Active)
		return;
	Cosmetics()->m_StaffInd = Active;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_StaffInd && !HasCosmeticEntity(CGameWorld::ENTTYPE_STAFF_IND))
		new CStaffInd(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetLissajous(bool Active)
{
	if(Cosmetics()->m_Lissajous == Active)
		return;
	Cosmetics()->m_Lissajous = Active;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_Lissajous && !HasCosmeticEntity(CGameWorld::ENTTYPE_LISSAJOUS))
		new CLissajous(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetHalo(bool Active)
{
	if(Cosmetics()->m_Halo == Active)
		return;
	Cosmetics()->m_Halo = Active;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_Halo && !HasCosmeticEntity(CGameWorld::ENTTYPE_HALO))
		new CHalo(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetTesseract(bool Active)
{
	if(Cosmetics()->m_Tesseract == Active)
		return;
	Cosmetics()->m_Tesseract = Active;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_Tesseract && !HasCosmeticEntity(CGameWorld::ENTTYPE_TESSERACT))
		new CTesseract(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetHeartHat(bool Active)
{
	if(Cosmetics()->m_HeartHat == Active)
		return;
	Cosmetics()->m_HeartHat = Active;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Cosmetics()->m_HeartHat && !HasCosmeticEntity(CGameWorld::ENTTYPE_HEART_HAT))
		new CHeartHat(&GameServer()->m_World, GetCid(), Pos);
}

void CPlayer::SetHatType(EHatType Type)
{
	if(Cosmetics()->m_HatType == Type)
		return;
	Cosmetics()->m_HatType = Type;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Type != EHatType::None && !HasCosmeticEntity(CGameWorld::ENTTYPE_HEAD_ITEM))
		new CHeadItem(&GameServer()->m_World, GetCid(), Pos, vec2(0, -45.0f));
}

void CPlayer::SetPetType(EPetType Type)
{
	if(Cosmetics()->m_PetType == Type)
		return;
	Cosmetics()->m_PetType = Type;
	const vec2 Pos = GetCharacter() ? GetCharacter()->GetPos() : vec2(0, 0);
	if(Type == EPetType::Pixel && !HasCosmeticEntity(CGameWorld::ENTTYPE_PIXEL_PET))
		new CPixelPet(&GameServer()->m_World, GetCid(), Pos);
	else if(Type == EPetType::Pickup && !HasCosmeticEntity(CGameWorld::ENTTYPE_PICKUPPET))
		new CPickupPet(&GameServer()->m_World, GetCid(), Pos);
}
// NOLINTEND(clang-analyzer-unix.Malloc)

void CPlayer::SetDeathEffect(EDeathEffect Type)
{
	Cosmetics()->m_DeathEffect = Type;
}
void CPlayer::SetDamageIndType(int Type)
{
	Cosmetics()->m_DamageIndType = Type;
}
void CPlayer::SetGunType(EGunType Type)
{
	Cosmetics()->m_GunType = Type;
	if(GetCharacter())
		GetCharacter()->UpdateCosmeticTunes();
}

void CPlayer::SetStrongBloody(bool Active)
{
	Cosmetics()->m_StrongBloody = Active;
	Cosmetics()->m_Bloody = false;
}

void CPlayer::HookPower(int Extra)
{
	if(Cosmetics()->m_HookPower == HOOKTYPE_NORMAL && Extra == HOOKTYPE_NORMAL)
		return;
	Cosmetics()->m_HookPower = Extra;
}

void CPlayer::SetEmoticonGun(int EmoteType)
{
	Cosmetics()->m_EmoticonGun = EmoteType;
}

void CPlayer::SetPhaseGun(bool Active)
{
	Cosmetics()->m_PhaseGun = Active;
}

void CPlayer::SetConfettiGun(bool Active)
{
	Cosmetics()->m_ConfettiGun = Active;
}

void CPlayer::SetInvisible(bool Active)
{
	m_Invisible = Active;
}

void CPlayer::SetIgnoreGameLayer(bool Active)
{
	m_IgnoreGamelayer = Active;
}

void CPlayer::SetObfuscated(bool Active)
{
	m_Obfuscated = Active;
}

void CPlayer::SetTelekinesisImmunity(bool Active)
{
	m_TelekinesisImmunity = Active;
}

void CPlayer::SetHidePowerUps(bool Active)
{
	Acc()->m_Configs.m_HidePowerUps = Active;
}

void CPlayer::SetHideDistractingEffects(bool Active)
{
	Acc()->m_Configs.m_HideDistractingEffects = Active;
}

void CPlayer::SetUseSpawnSolo(bool Active)
{
	Acc()->m_Configs.m_UseSpawnSolo = Active;
	if(Active)
		return;

	// Drop an active spawn solo right away instead of waiting for the next spawn
	CCharacter *pChr = GetCharacter();
	if(pChr && pChr->Core()->m_SpawnSolo)
		pChr->SetSpawnSolo(false);
}

static const char *GetAbilityName(EAbility Type)
{
	switch(Type)
	{
	case EAbility::None:
		return "None";
	case EAbility::Telekinesis:
		return "Telekinesis";
	case EAbility::Firework:
		return "Firework";
	case EAbility::Meteor:
		return "Meteor";
	default:
		return "Unknown";
	}
	return "Unknown";
}

void CPlayer::SetAbility(EAbility Type)
{
	if(m_Ability == Type)
		return;

	m_Ability = Type;

	if(m_Ability <= EAbility::None)
		return;

	SendChatFmt("Ability set to %s", GetAbilityName(m_Ability));
	SendChat("Use f3 (Vote Yes) to use your Ability");
}

void CPlayer::DisableAllCosmetics()
{
	Cosmetics()->Reset();
}

bool CPlayer::HasCosmeticEntity(int Type)
{
	for(CEntity *pEnt : GameServer()->m_World.EntitiesOfType(Type))
		if(static_cast<CEntityOwned *>(pEnt)->m_Owner == GetCid())
			return true;
	return false;
}

int CPlayer::NumDDraceHudRows()
{
	if(Server()->IsSixup(GetCid()) || GameServer()->GetClientVersion(GetCid()) < VERSION_DDNET_NEW_HUD)
		return 0;

	CCharacter *pChr = GetCharacter();
	if((GetTeam() == TEAM_SPECTATORS || IsPaused()) && SpectatorId() >= 0 && GameServer()->GetPlayerChar(SpectatorId()))
		pChr = GameServer()->GetPlayerChar(SpectatorId());

	if(!pChr)
		return 0;

	int Rows = 0;
	if(pChr->Core()->m_EndlessJump || pChr->Core()->m_EndlessHook || pChr->Core()->m_Jetpack || pChr->Core()->m_HasTelegunGrenade || pChr->Core()->m_HasTelegunGun || pChr->Core()->m_HasTelegunLaser)
		Rows++;
	if(pChr->Core()->m_Solo || pChr->Core()->m_SpawnSolo || pChr->Core()->m_CollisionDisabled || pChr->Core()->m_Passive ||
		pChr->Core()->m_HookHitDisabled || pChr->Core()->m_HammerHitDisabled || pChr->Core()->m_ShotgunHitDisabled ||
		pChr->Core()->m_GrenadeHitDisabled || pChr->Core()->m_LaserHitDisabled ||
		!pChr->GetCurrentTuning()->m_PlayerHammering ||
		!pChr->GetCurrentTuning()->m_PlayerHooking ||
		!pChr->GetCurrentTuning()->m_PlayerCollision)
		Rows++;
	if(pChr->Teams()->IsPractice(pChr->Team()) || pChr->Teams()->TeamLocked(pChr->Team()) || pChr->Core()->m_DeepFrozen || pChr->Core()->m_LiveFrozen)
		Rows++;

	return Rows;
}

// Broadcasts like opening a lootcase or having a bot client are more important than area broadcasts or stuff like that
bool CPlayer::HasImportantBroadcast() const
{
	return m_LootBoxData.m_Ticks > 0;
}

void CPlayer::SendBroadcast(const char *pText)
{
	if(!str_comp(m_BroadcastData.m_aMessage, pText) && m_BroadcastData.m_Time + Server()->TickSpeed() * 9 > Server()->Tick())
		return;

	str_copy(m_BroadcastData.m_aMessage, pText);
	m_BroadcastData.m_Time = Server()->Tick();

	GameServer()->SendBroadcast(pText, GetCid());
}

void CPlayer::SendBroadcastHud(const std::vector<std::string> &Messages, int Offset)
{
	if(Messages.empty())
		return;
	if(HasImportantBroadcast())
		return; // Other broadcast is being sent

	char aBuf[256] = "";
	Offset = std::max(Offset, 0);
	int NextLines = NumDDraceHudRows() + Offset;

	if(GameServer()->m_VoteCloseTime && m_VotePos == 0 && NextLines < 5 && NextLines > 1)
		NextLines = 5;

	for(int i = 0; i < NextLines; i++)
		str_append(aBuf, "\n", sizeof(aBuf));

	for(const std::string &Message : Messages)
	{
		str_append(aBuf, Message.c_str(), sizeof(aBuf));
		str_append(aBuf, "\n", sizeof(aBuf));
	}

	if(!Server()->IsSixup(GetCid()))
		for(int i = 0; i < 137; i++) // 16:9 ratio default font
			str_append(aBuf, " ", sizeof(aBuf));

	SendBroadcast(aBuf);
}

void CPlayer::SendChat(const char *pMsg)
{
	GameServer()->SendChatTarget(GetCid(), pMsg);
}

void CPlayer::SendChatFmt(const char *pFmt, ...)
{
	char aBuf[1024];
	va_list args;
	va_start(args, pFmt);
	str_format_v(aBuf, sizeof(aBuf), pFmt, args);
	va_end(args);
	SendChat(aBuf);
}

bool CPlayer::CanReport()
{
	if(!Acc()->m_LoggedIn)
		return false;

	if(OwnsItem(EItemId::SuperUser))
		return true;

	const int PlaytimeHours = Acc()->m_Playtime / 60;
	bool HasPlayedEnough = PlaytimeHours >= g_Config.m_SvReportsMinPlaytimeForBypass && g_Config.m_SvReportsPlaytimeBypass;

	int ReportDelay = g_Config.m_SvReportsDelay;
	if(HasPlayedEnough)
		ReportDelay *= 0.5f; // reduce cooldown

	if(m_LastReport + Server()->TickSpeed() * ReportDelay > Server()->Tick())
		return false; // cooldown between reports

	const int MinRegisterTime = g_Config.m_SvReportsMinAccountAge * 60;
	int64_t Now = time(0);
	if(Acc()->m_RegisterDate + MinRegisterTime > Now && !HasPlayedEnough)
		return false;

	return true;
}

float CPlayer::GetClientPred() const
{
	float Ping = (m_Latency.m_Min) / 10.0f - 0.8f;
	return std::max(Ping + m_PredMargin, 2.2f);
}

int CPlayer::GetSubPage()
{
	return GameServer()->m_VoteMenu.GetSubPage(m_ClientId);
}
int CPlayer::GetPage()
{
	return GameServer()->m_VoteMenu.GetPage(m_ClientId);
}

void CPlayer::SetPage(int Page)
{
	GameServer()->m_VoteMenu.SetPage(m_ClientId, Page);
}
void CPlayer::SetSubPage(int SubPage)
{
	GameServer()->m_VoteMenu.SetSubPage(m_ClientId, SubPage);
}

float CPlayer::StatMultiplier()
{
	float Multiplier = 1.0f;
	if(GameServer()->IsWeekend())
		Multiplier += 1.0f;

	if(GameServer()->m_BoostData.m_Ticks > 0)
		Multiplier += GameServer()->m_BoostData.m_Boost;

	if(!Acc()->m_LoggedIn)
		return Multiplier;

	bool FoundOne = false;
	for(int ClientId = 0; ClientId < Server()->MaxClients(); ClientId++)
	{
		if(Server()->ClientSlotEmpty(ClientId))
			continue;
		CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
		if(!pPlayer)
			continue;
		if(pPlayer->OwnsItem(EItemId::Booster))
		{
			if(!FoundOne)
				Multiplier += 1.5f;
			else
				Multiplier += 0.5f; // Give 0.5x boost for every extra server booster
			FoundOne = true;
		}
	}

	if(OwnsItem(EItemId::VIP))
		Multiplier += 2.5f;
	if(OwnsItem(EItemId::MVP))
		Multiplier += 3.5f;
	return Multiplier;
}

bool CPlayer::SendToMap(int Idx)
{
	if(!g_Config.m_SvMultimap)
	{
		log_error("multimap", "Failed to send to map index %d: multimap is disabled", Idx);
		return false;
	}
	if(Idx == m_MultiMapIndex)
		return true;

	if(!GameServer()->MultiMapLoaded(Idx))
		return false;

	if(!GameServer()->m_vMultiMaps[Idx]->m_LoadedSwitchers)
	{
		GameServer()->m_World.InitSwitchers(GameServer()->Collision(Idx)->m_HighestSwitchNumber, Idx);
		for(auto &Switcher : GameServer()->Switchers()[Idx])
			Switcher.m_Initial = true;
		GameServer()->m_vMultiMaps[Idx]->m_LoadedSwitchers = true;
	}
	if(!GameServer()->m_vMultiMaps[Idx]->m_CreatedEntities)
	{
		GameServer()->CreateAllEntities(true, Idx);
		GameServer()->m_vMultiMaps[Idx]->m_CreatedEntities = true;
	}

	if(!Server()->ClientIngame(GetCid()))
		return false;

	int CurMapIndex = MultiMapIdx();

	// leave team and die on the old map
	CGameTeams &Teams = GameServer()->m_pController->Teams();
	const int Team = Teams.m_Core.Team(GetCid());
	if(Team != TEAM_FLOCK && Team != TEAM_SUPER)
		Teams.SetForceCharacterTeam(GetCid(), TEAM_FLOCK);
	if(CCharacter *pChr = GetCharacter())
		pChr->Die(GetCid(), WEAPON_GAME);

	const char *pMapName = Idx != DefaultMapIndex ? GameServer()->m_vMultiMaps[Idx]->m_pMap->BaseName() : GameServer()->Map()->BaseName();
	if(!Server()->SendMapByName(GetCid(), pMapName))
		return false;
	m_MultiMapIndex = Idx;

	GameServer()->m_ZoneManager.OnClientReset(GetCid(), CurMapIndex);

	SetSpectatorId(-1);
	for(int ClientId = 0; ClientId < Server()->MaxClients(); ClientId++)
	{
		if(Server()->ClientSlotEmpty(ClientId))
			continue;
		CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
		if(pPlayer && pPlayer->SpectatorId() == GetCid())
			pPlayer->SetSpectatorId(-1);
	}

	// command infos are resent in OnClientMapReloaded, the client drops them while loading
	if(MultiMapIdx() != DefaultMapIndex)
		SendChat("Use /exit to leave to the main map.");

	return true;
}

int CPlayer::GetShowOthers()
{
	int CurrentTick = Server()->Tick();

	if(m_ShowOthersCacheTick == CurrentTick)
	{
		return m_CachedShowOthers;
	}

	for(CServerComponent *pComponent : GameServer()->m_vpComponents)
	{
		int Value = pComponent->ShowOthers(this);
		if(Value != -1)
		{
			m_CachedShowOthers = Value;
			m_ShowOthersCacheTick = CurrentTick;
			return Value;
		}
	}

	m_CachedShowOthers = m_ShowOthers;
	m_ShowOthersCacheTick = CurrentTick;
	return m_ShowOthers;
}

void CPlayer::HandleTelekinesis()
{
	int &TeleId = m_TelekinesisId;
	if(!CheckClientId(TeleId))
		return;
	CCharacter *pChr = GetCharacter();

	CCharacter *pTeleChr = GameServer()->GetPlayerChar(TeleId);

	if(!IsPaused() && GetTeam() != TEAM_SPECTATORS)
		m_GrabbedWhileSpec = false;

	if(pTeleChr)
	{
		if(!pTeleChr->GetPlayer())
		{
			TeleId = -1;
			return;
		}
		if(!pTeleChr->IsAlive())
			return;

		if(pTeleChr->GetPlayer()->m_TelekinesisImmunity)
		{
			TeleId = -1;
			return;
		}

		const bool TelekinesisWeapoin = pChr && pChr->GetActiveWeapon() == WEAPON_TELEKINESIS;

		if(TelekinesisWeapoin || m_Ability == EAbility::Telekinesis)
		{
			pTeleChr->SetPosition(GetCursorPos(m_GrabbedWhileSpec));
			pTeleChr->ResetVelocity();
		}
		else
		{
			TeleId = -1;
			return;
		}
	}
}

void CPlayer::DoTelekinesis()
{
	bool SpecPos = IsPaused() || GetTeam() == TEAM_SPECTATORS;
	const vec2 CursorPos = GetCursorPos(SpecPos);
	CCharacter *pChr = GetCharacter();

	if(m_TelekinesisId == -1)
	{
		float Zoom = std::max(1.5f, m_CameraInfo.GetZoom());
		CCharacter *pClosest = GameServer()->m_World.ClosestCharacter(CursorPos, CCharacterCore::PhysicalSize() * Zoom, pChr);
		if(!pClosest)
			return; // no one close
		if(!pClosest->IsAlive())
			return; // dead
		for(int i = 0; i < Server()->MaxClients(); i++)
		{
			const CPlayer *pPlayer = GameServer()->m_apPlayers[i];
			if(pPlayer && pPlayer->m_TelekinesisId == pClosest->GetPlayer()->GetCid())
				return; // already telekinesis
		}
		if(GetShowOthers() != SHOW_OTHERS_ON && pChr)
		{
			if(!pChr->Teams()->m_Core.SameTeam(GetCid(), pClosest->GetPlayer()->GetCid()) && pChr->Team() != TEAM_SUPER)
				return; // not same team
		}

		if(pClosest->GetPlayer()->m_TelekinesisId == GetCid())
			return; // dont telekinesis back
		if(pClosest->GetPlayer()->m_TelekinesisImmunity)
			return; // immunity
		m_TelekinesisId = pClosest->GetPlayer()->GetCid();
		m_GrabbedWhileSpec = SpecPos;
	}
	else
		m_TelekinesisId = -1;

	CClientMask &TeamMask = CClientMask().set();
	if(pChr)
		TeamMask = pChr->TeamMask();
	else if(m_TelekinesisId >= 0 && GameServer()->GetPlayerChar(m_TelekinesisId))
		TeamMask = GameServer()->GetPlayerChar(m_TelekinesisId)->TeamMask();

	GameServer()->CreateSound(CursorPos, SOUND_NINJA_HIT, TeamMask);

	m_VoteActionDelay = 125 * Server()->TickSpeed() / 1000;
}

void CPlayer::VoteAction(EVoteAction Action)
{
	if(Server()->ClientSlotEmpty(GetCid()))
		return;

	if(GameServer()->m_VoteCloseTime && (m_Vote == 0 || (m_Vote != 0 && (m_PlayerFlags & PLAYERFLAG_SCOREBOARD))))
		return;

	const EAbility Ability = m_Ability;

	const bool NoCooldown = Server()->GetAuthedState(GetCid());

	const bool F3 = Action == EVoteAction::Yes;
	const bool F4 = Action == EVoteAction::No;

	CCharacter *pChr = GetCharacter();
	if(F3 && (m_VoteActionDelay <= 0 || NoCooldown))
	{
		if(Ability == EAbility::Telekinesis)
		{
			DoTelekinesis();
		}
		else if(pChr && Ability == EAbility::Firework)
		{
			new CFirework(&GameServer()->m_World, GetCid(), pChr->GetPos());
			m_VoteActionDelay = Server()->TickSpeed() * 2.5f;
		}
		if(pChr && Ability == EAbility::Meteor)
		{
			const vec2 Pos = GetCursorPos(true);
			new CMeteor(&GameServer()->m_World, GetCid(), Pos);
			GameServer()->CreateSound(Pos, SOUND_LASER_BOUNCE, pChr->TeamMask());

			float FireDelay = GameServer()->GlobalTuning(MultiMapIdx())->GetCustomWeaponFireDelay(WEAPON_METEOR);
			m_VoteActionDelay = FireDelay * Server()->TickSpeed() / 1000;
		}
	}

	if(IsPaused())
		return;

	const bool WeaponDropsEnabled = g_Config.m_SvWeaponDrops && g_Config.m_SvWeaponDropsVoteNo;
	const bool AccountDropsEnabled = Acc()->m_LoggedIn && Acc()->m_Configs.m_WeaponDropsUsingVoteNo;

	if(F4 && pChr && WeaponDropsEnabled && AccountDropsEnabled)
	{
		const vec2 Dir = normalize(vec2(pChr->Input()->m_TargetX, pChr->Input()->m_TargetY));
		const int Type = pChr->GetActiveWeapon();

		pChr->DropWeapon(Type, pChr->GetVelocity() * 0.7f + Dir * vec2(5.0f, 6.0f));
	}
}

vec2 CPlayer::GetCursorPos(bool UseSpecPosIfPaused)
{
	CCharacter *pChr = GetCharacter();
	const vec2 ViewPos = m_ViewPos;
	vec2 CursorPos = ViewPos;
	if(pChr)
		CursorPos = pChr->GetCursorPos();
	if(UseSpecPosIfPaused && IsPaused())
		CursorPos = ViewPos;

	return CursorPos;
}
