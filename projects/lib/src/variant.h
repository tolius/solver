#ifndef SOLVER_VARIANT_H
#define SOLVER_VARIANT_H

#include <cstddef>
#include <cstdint>

// Variant of the build, chosen at compile time (CMake SOLVER_VARIANT): ANTI (antichess)
// or ATOMIC. A build supports only its own variant.
#if defined(ANTI) == defined(ATOMIC)
#error "define exactly one of ANTI and ATOMIC"
#endif

namespace variant
{
#ifdef ATOMIC
	constexpr bool is_atomic = true;
	constexpr const char* NAME = "atomic"; // CuteChess board and UCI_Variant
	constexpr const char* PGN_TAG = "[Variant \"Atomic\"]";
	constexpr const char* NNUE_PREFIX = "atomic-";
	constexpr const char* APP_NAME = "Solver Atomic"; // also the name of the settings file
	// Watkins proof tables exist for antichess only (LosingLoeser: losingloeser_atomic)
	constexpr bool HAS_WATKINS = false;
	constexpr const char* ENGINE_TAG = "atomic";
#else
	constexpr bool is_atomic = false;
	constexpr const char* NAME = "antichess";
	constexpr const char* PGN_TAG = "[Variant \"Antichess\"]";
	constexpr const char* NNUE_PREFIX = "antichess-";
	constexpr const char* APP_NAME = "Solver";
	constexpr bool HAS_WATKINS = true;
	constexpr const char* ENGINE_TAG = "antichess";
#endif
	constexpr bool ENGINE_VARIANT_OPTIONAL = !is_atomic;
	// The engine evaluation used in auto mode: atomic only with NNUE (auto mode needs the
	// NNUE file), antichess without NNUE. Manual mode can use either.
	constexpr bool AUTO_NNUE = is_atomic;

	// Pieces of the complete DTW tablebase (antichess: all 2-4-piece tables, atomic: all
	// 3-5-piece tables). Positions with up to TB_PIECES pieces are solved by the tablebase;
	// with TB_PIECES + 1 pieces only if that table is there (some antichess 5-piece tables).
	constexpr size_t TB_PIECES = is_atomic ? 5 : 4;

	// Key of the variant in the .spec file of a solution; a missing key means antichess
	// (files created before atomic support)
	constexpr const char* SPEC_KEY = "variant";
	constexpr const char* SPEC_DEFAULT = "antichess";

	// Number of our moves to win for an EGTB value of `plies` > 0 (from the side to move).
	// Antichess: the game ends on the winner's turn (even plies), atomic: right after the
	// winner's move (odd plies); e.g. "#1" for antichess 2 and atomic 1.
	constexpr int16_t tb_win_moves(int16_t plies) { return is_atomic ? (plies + 1) / 2 : plies / 2; }
}

#endif // SOLVER_VARIANT_H
