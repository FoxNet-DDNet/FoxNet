// Based on F-DDrace by fokkonaut (zlib license), original version by fstd, improved by jupeyy
#ifndef GAME_SERVER_FOXNET_ENTITIES_TEXT_TEXT_H
#define GAME_SERVER_FOXNET_ENTITIES_TEXT_TEXT_H

#include <base/log.h>
#include <base/vmath.h>

#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <game/server/entity.h>
#include <game/server/gamecontext.h>
#include <game/server/gameworld.h>

#include <vector>

#define MAX_TEXT_LEN 32

constexpr int GlyphH = 8;
constexpr int GlyphW = 5;

#define EMPTY_GLYPH \
	{ \
		{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, { false, false, false, false, false } \
	}

static const bool asciiTable[256][GlyphH][GlyphW] = {
	EMPTY_GLYPH, // 0
	EMPTY_GLYPH, // 1
	EMPTY_GLYPH, // 2
	EMPTY_GLYPH, // 3
	EMPTY_GLYPH, // 4
	EMPTY_GLYPH, // 5
	EMPTY_GLYPH, // 6
	EMPTY_GLYPH, // 7
	EMPTY_GLYPH, // 8
	EMPTY_GLYPH, // 9
	EMPTY_GLYPH, // 10
	EMPTY_GLYPH, // 11
	EMPTY_GLYPH, // 12
	EMPTY_GLYPH, // 13
	EMPTY_GLYPH, // 14
	EMPTY_GLYPH, // 15
	EMPTY_GLYPH, // 16
	EMPTY_GLYPH, // 17
	EMPTY_GLYPH, // 18
	EMPTY_GLYPH, // 19
	EMPTY_GLYPH, // 20
	EMPTY_GLYPH, // 21
	EMPTY_GLYPH, // 22
	EMPTY_GLYPH, // 23
	EMPTY_GLYPH, // 24
	EMPTY_GLYPH, // 25
	EMPTY_GLYPH, // 26
	EMPTY_GLYPH, // 27
	EMPTY_GLYPH, // 28
	EMPTY_GLYPH, // 29
	EMPTY_GLYPH, // 30
	EMPTY_GLYPH, // 31
	EMPTY_GLYPH, // 32
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 33 !
	{{false, true, true, false, false}, {false, true, true, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 34 "
	{{false, true, false, true, false}, {true, true, true, true, true}, {false, true, false, true, false}, {true, true, true, true, true}, {false, true, false, true, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 35 #
	EMPTY_GLYPH, // 36 $
	EMPTY_GLYPH, // 37 %
	EMPTY_GLYPH, // 38 &
	{{false, false, true, false, false}, {false, false, true, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 39 '
	{{false, false, true, false, false}, {false, true, false, false, false}, {false, true, false, false, false}, {false, true, false, false, false}, {false, true, false, false, false}, {false, true, false, false, false}, {false, true, false, false, false}, {false, false, true, false, false}}, // 40 (
	{{false, false, true, false, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, true, false, false}}, // 41 )
	{{false, true, false, true, false}, {false, false, true, false, false}, {false, true, false, true, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 42 *
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, true, true, true, false}, {false, false, true, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 43 +
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, true, false, false}}, // 44 ,
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 45 -
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 46 .

	{{false, false, false, true, false}, {false, false, false, true, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, true, false, false, false}, {false, true, false, false, false}, {false, false, false, false, false}}, // 47 /
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, true, false, true, false}, {false, true, false, true, false}, {false, true, false, true, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 48 0
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, true, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 49 1
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, true, true, true, false}, {false, true, false, false, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 50 2
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 51 3
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, false, true, false}, {false, true, false, true, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, false, false, false}}, // 52 4
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, true, false, false, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 53 5
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, true, true, false}, {false, true, false, false, false}, {false, true, true, true, false}, {false, true, false, true, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 54 6
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, true, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 55 7
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, true, false, true, false}, {false, true, true, true, false}, {false, true, false, true, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 56 8
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, true, false, true, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 57 9
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 58 :
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, true, false, false}}, // 59 ;
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, true, false}, {false, false, true, false, false}, {false, true, false, false, false}, {false, false, true, false, false}, {false, false, false, true, false}}, // 60 <
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 61 =
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, true, false, false, false}, {false, false, true, false, false}, {false, false, false, true, false}, {false, false, true, false, false}, {false, true, false, false, false}}, // 62 >
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, false, true, true, false}, {false, false, false, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 63 ?
	{{false, false, false, false, false}, {false, true, true, true, true}, {true, false, false, false, true}, {true, false, true, true, true}, {true, false, true, false, true}, {true, false, true, true, true}, {true, false, false, false, false}, {false, true, true, true, false}}, // 64 @
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, false, false}, {true, false, false, true, false}, {true, true, true, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 65 A
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 66 B
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {false, true, true, false, false}, {false, false, false, false, false}}, // 67 C
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 68 D
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 69 E
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {false, false, false, false, false}}, // 70 F
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, true, false}, {true, false, false, false, false}, {true, false, true, true, false}, {true, false, false, true, false}, {true, true, true, true, false}, {false, false, false, false, false}}, // 71 G
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, true, true, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 72 H
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 73 I
	{{false, false, false, false, false}, {true, true, true, true, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, false, true, false}, {true, false, false, true, false}, {false, true, true, false, false}, {false, false, false, false, false}}, // 74 J
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, true, false}, {true, false, true, false, false}, {true, true, false, false, false}, {true, false, true, false, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 75 K
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 76 L
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, true}, {true, true, false, true, true}, {true, false, true, false, true}, {true, false, false, false, true}, {true, false, false, false, true}, {false, false, false, false, false}}, // 77 M
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, true, false}, {true, true, false, true, false}, {true, false, true, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 78 N
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, true, true, false, false}, {false, false, false, false, false}}, // 79 O
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {false, false, false, false, false}}, // 80 P
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, true, true, false, false}, {false, false, false, true, false}}, // 81 Q
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 82 R
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {true, false, false, false, false}, {false, true, true, false, false}, {false, false, false, true, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 83 S
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, true, true}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 84 T
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, true, true, false, false}, {false, false, false, false, false}}, // 85 U
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, true}, {true, false, false, false, true}, {false, true, false, true, false}, {false, true, false, true, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 86 V
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, true}, {true, false, false, false, true}, {true, false, true, false, true}, {true, false, true, false, true}, {false, true, false, true, false}, {false, false, false, false, false}}, // 87 W
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, false, true, false}, {false, true, false, true, false}, {false, false, true, false, false}, {false, true, false, true, false}, {false, true, false, true, false}, {false, false, false, false, false}}, // 88 X
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, true}, {true, false, false, false, true}, {false, true, false, true, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 89 Y
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, false, true, false, false}, {false, true, false, false, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 90 Z
	{{true, true, true, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, true, true, false, false}}, // 91 [
	{{false, true, false, false, false}, {false, true, false, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, false, false, false}}, // 92 "\"
	{{false, false, true, true, true}, {false, false, false, false, true}, {false, false, false, false, true}, {false, false, false, false, true}, {false, false, false, false, true}, {false, false, false, false, true}, {false, false, false, false, true}, {false, false, true, true, true}}, // 93 ]
	{{false, false, true, false, false}, {false, true, false, true, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 94 ^
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, true, false}}, // 95 _
	{{false, true, false, false, false}, {false, false, true, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}, {false, false, false, false, false}}, // 96 `
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, false, false}, {true, false, false, true, false}, {true, true, true, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 65 a
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 66 b
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {false, true, true, false, false}, {false, false, false, false, false}}, // 67 c
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 68 d
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 69 e
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {false, false, false, false, false}}, // 70 f
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, true, false}, {true, false, false, false, false}, {true, false, true, true, false}, {true, false, false, true, false}, {true, true, true, true, false}, {false, false, false, false, false}}, // 71 g
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, true, true, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 72 h
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 73 i
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, true, false}, {false, false, false, true, false}, {false, false, false, true, false}, {true, false, false, true, false}, {false, true, true, false, false}, {false, false, false, false, false}}, // 74 j
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, true, false}, {true, false, true, false, false}, {true, true, false, false, false}, {true, false, true, false, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 75 k
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 76 l
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, true}, {true, true, false, true, true}, {true, false, true, false, true}, {true, false, false, false, true}, {true, false, false, false, true}, {false, false, false, false, false}}, // 77 m
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, true, false}, {true, true, false, true, false}, {true, false, true, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 78 n
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, true, true, false, false}, {false, false, false, false, false}}, // 79 o
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, true, true, false, false}, {true, false, false, false, false}, {true, false, false, false, false}, {false, false, false, false, false}}, // 80 p
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, true, true, false, false}, {false, false, false, true, false}}, // 81 q
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, true, true, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, false, false, false, false}}, // 82 r
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {true, false, false, false, false}, {false, true, true, false, false}, {false, false, false, true, false}, {true, true, true, false, false}, {false, false, false, false, false}}, // 83 s
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, true, true, true, true}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 84 t
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {true, false, false, true, false}, {false, true, true, false, false}, {false, false, false, false, false}}, // 85 u
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, true}, {true, false, false, false, true}, {false, true, false, true, false}, {false, true, false, true, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 86 v
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, true}, {true, false, false, false, true}, {true, false, true, false, true}, {true, false, true, false, true}, {false, true, false, true, false}, {false, false, false, false, false}}, // 87 w
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, false, true, false}, {false, true, false, true, false}, {false, false, true, false, false}, {false, true, false, true, false}, {false, true, false, true, false}, {false, false, false, false, false}}, // 88 x
	{{false, false, false, false, false}, {false, false, false, false, false}, {true, false, false, false, true}, {true, false, false, false, true}, {false, true, false, true, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, false, false, false}}, // 89 y
	{{false, false, false, false, false}, {false, false, false, false, false}, {false, true, true, true, false}, {false, false, false, true, false}, {false, false, true, false, false}, {false, true, false, false, false}, {false, true, true, true, false}, {false, false, false, false, false}}, // 90 z
	{{false, false, true, true, false}, {false, true, false, false, false}, {false, true, false, false, false}, {true, true, false, false, false}, {true, true, false, false, false}, {false, true, false, false, false}, {false, true, false, false, false}, {false, false, true, true, false}}, // 123 {
	{{false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}, {false, false, true, false, false}}, // 124 |
	{{false, true, true, false, false}, {false, false, false, true, false}, {false, false, false, true, false}, {false, false, false, true, true}, {false, false, false, true, true}, {false, false, false, true, false}, {false, false, false, true, false}, {false, true, true, false, false}}, // 125 }
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
	EMPTY_GLYPH,
};

class CTextData
{
public:
	int m_Id;
	vec2 m_Pos;
};

class CText : public CEntity
{
public:
	int m_AliveTicks;
	int m_CurTicks;
	int m_StartTick;

	int m_Owner;

	CClientMask m_Mask;

	std::vector<CTextData> m_vData;

	float m_CenterX;

	char m_aText[MAX_TEXT_LEN];

	void SetData(float Cell);
	void ClearData(bool FreeSnapIds);

	CText(CGameWorld *pGameWorld, int MultiMapIdx, int Owner, vec2 Pos, int AliveTicks, const char *pText, int EntType);
	~CText() override { ClearData(true); }

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override {}
};

inline void CText::ClearData(bool FreeSnapIds)
{
	if(FreeSnapIds)
	{
		for(const auto &Data : m_vData)
			Server()->SnapFreeId(Data.m_Id);
	}

	m_vData.clear();
}

inline void CText::Reset()
{
	if(m_MarkedForDestroy)
		return;

	if(g_Config.m_SvLogExtra >= 2)
		log_info("text", "Reset");

	ClearData(true);

	m_MarkedForDestroy = true;
}

inline void CText::Tick()
{
	if(m_MarkedForDestroy)
		return;

	if(++m_CurTicks - m_StartTick > m_AliveTicks)
		Reset();
}

inline float GlyphYOffset(unsigned char c)
{
	switch(c)
	{
	case '{':
	case '}':
	case '\\':
	case '/':
	case '[':
	case ']':
		return 0.45f;

	//case 'g':
	//case 'p':
	//case 'q':
	//case 'j':
	//case 'f':
	//	return 0.85f;
	default:
		return 0.0f;
	}
}

// Horizontal gap per glyph (in columns)
inline float GlyphXGap(unsigned char c)
{
	switch(c)
	{
	case ' ':
		return 1.65f; // bigger gap for space
	default:
		return 0.75f; // normal positive gap for letters
	}
}

inline void CText::SetData(float Cell)
{
	vec2 Base = m_Pos;
	int Len = str_length(m_aText);

	// Horizontal cursor measured in columns
	float CursorColsX = 0;

	for(int Ci = 0; Ci < Len && Ci < MAX_TEXT_LEN; ++Ci)
	{
		unsigned char Ch = (unsigned char)m_aText[Ci];

		// Find tight horizontal bounds for the glyph: [minC, maxC]
		int MinC = GlyphW; // first column with a pixel
		int MaxC = -1; // last column with a pixel

		for(int r = 0; r < GlyphH; ++r)
		{
			for(int c = 0; c < GlyphW; ++c)
			{
				if(asciiTable[Ch][r][c])
				{
					if(c < MinC)
						MinC = c;
					if(c > MaxC)
						MaxC = c;
				}
			}
		}

		// Handle empty glyphs (no pixels): width 0, but still add gap
		float TightWidth = (MaxC >= MinC) ? (float)(MaxC - MinC + 1) : 0.0f;

		// Compute vertical offset in cells for this glyph
		const float OffCellsY = GlyphYOffset(Ch) - 2.0f;

		// Render only the tight columns
		if(TightWidth > 0.0f)
		{
			for(int r = 0; r < GlyphH; ++r)
			{
				for(int c = MinC; c <= MaxC; ++c)
				{
					if(!asciiTable[Ch][r][c])
						continue;

					// Use cell offsets first, then scale
					const float HeightCells = (float)r;
					const float WidthCells = (float)(c - MinC);

					vec2 P = Base + vec2((CursorColsX + WidthCells) * Cell * 0.70f,
								(HeightCells + OffCellsY) * Cell * 0.70f);
					std::optional<int> Id = Server()->SnapNewId();

					if(Id.has_value())
						m_vData.push_back({Id.value(), P});
				}
			}
		}

		// Advance cursor by tight glyph width + per-glyph gap (in columns), then scale uniformly
		CursorColsX += TightWidth + GlyphXGap(Ch);
	}
	m_CenterX = (CursorColsX * Cell * 0.70f) / 2.0f;
}

inline CText::CText(CGameWorld *pGameWorld, int MultiMapIdx, int Owner, vec2 Pos, int AliveTicks, const char *pText, int EntType) :
	CEntity(pGameWorld, MultiMapIdx, EntType, false, Pos)
{
	m_AliveTicks = AliveTicks;
	m_CurTicks = 0;
	m_Owner = Owner;
	m_StartTick = Server()->Tick();
	str_copy(m_aText, pText ? pText : "", sizeof(m_aText));
}

class CProjectileText : public CText
{
	int m_Type;

public:
	CProjectileText(CGameWorld *pGameWorld, int MultiMapIdx, int Owner, vec2 Pos, int AliveTicks, const char *pText, int Type = WEAPON_HAMMER);

	void Snap(int SnappingClient) override;
};

class CLaserText : public CText
{
public:
	CLaserText(CGameWorld *pGameWorld, int MultiMapIdx, int Owner, vec2 Pos, int AliveTicks, const char *pText);

	void Snap(int SnappingClient) override;
};

#endif // GAME_SERVER_FOXNET_ENTITIES_TEXT_TEXT_H
