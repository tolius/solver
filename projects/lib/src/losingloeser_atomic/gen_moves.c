#include "losing.h"
#define FlagEP (1 << 15)
#define DEBUG 0

// Atomic rules (as in Fairy-Stockfish): a capture explodes the capturing piece, the captured
// piece and all pieces around the target square except pawns; kings can't capture; the game
// ends when a king explodes; touching kings can't give check; castling is the king "capturing"
// its own rook (e1h1), as in Polyglot and Cute Chess.

#define Bitboard2(x, y) ((1ULL<<(x)) | (1ULL<<(y)))
const static uint64 WhiteEP[8] =
{ Bitboard2(B4,B4), Bitboard2(A4,C4), Bitboard2(B4,D4), Bitboard2(C4,E4),
  Bitboard2(D4,F4), Bitboard2(E4,G4), Bitboard2(F4,H4), Bitboard2(G4,G4) };
const static uint64 BlackEP[8] =
{ Bitboard2(B5,B5), Bitboard2(A5,C5), Bitboard2(B5,D5), Bitboard2(C5,E5),
  Bitboard2(D5,F5), Bitboard2(E5,G5), Bitboard2(F5,H5), Bitboard2(G5,G5) };

#define IS_WHITE(pi) ((pi) <= wEnumK)

////////////////////////////////////////////////////////////////////////

#define MAX_DEPTH 750 /* should be less than 4096/5 for string arrays */

// Castling rights lost when a piece leaves, arrives at or explodes on the square
static inline uint8 castle_lost(int sq)
{
	switch (sq)
	{
	case A1: return CastleWQ;
	case H1: return CastleWK;
	case E1: return CastleWK | CastleWQ;
	case A8: return CastleBQ;
	case H8: return CastleBK;
	case E8: return CastleBK | CastleBQ;
	}
	return 0;
}

uint64 CastleHash(uint8 castle)
{
	uint64 h = 0;
	int i;
	for (i = 0; i < 4; i++)
		if (castle & (1 << i))
			h ^= ZobristCastle[i];
	return h;
}

static inline void toggle(typePOS* POS, int pi, int sq)
{
	POS->bitboard[pi] ^= SqSet[sq];
	POS->bitboard[IS_WHITE(pi) ? wEnumOcc : bEnumOcc] ^= SqSet[sq];
}

// Squares of the king and the rook after castling with the rook on rook_sq
static inline int castle_king_to(int king_sq, int rook_sq) { return (king_sq & 070) + (rook_sq > king_sq ? FG : FC); }
static inline int castle_rook_to(int king_sq, int rook_sq) { return (king_sq & 070) + (rook_sq > king_sq ? FF : FD); }

static void DoMove(typePOS* POS, uint16 mv)
{
	int fr, to, pi, cp, sq, p;
	uint8 castle;
	uint64 T;
	typeDYNAMIC* D;
	memcpy(POS->DYN + 1, POS->DYN, 16);
	D = ++POS->DYN;
	D->rev++;
	D->mv = mv;
	D->num_exp = 0;
	D->HASH ^= ZobristWTM;
	if (D->ep)
	{
		D->HASH ^= ZobristEP[D->ep & 7];
		D->ep = 0;
	}
	fr = FROM(mv);
	to = TO(mv);
	pi = POS->sq[fr];
	cp = POS->sq[to];
	D->cp = cp;
	castle = D->castle & ~(castle_lost(fr) | castle_lost(to));
	if (cp && IS_WHITE(cp) == IS_WHITE(pi)) // castling
	{
		int kto = castle_king_to(fr, to);
		int rto = castle_rook_to(fr, to);
		POS->sq[fr] = POS->sq[to] = 0;
		toggle(POS, pi, fr);
		toggle(POS, cp, to);
		POS->sq[kto] = pi;
		POS->sq[rto] = cp;
		toggle(POS, pi, kto);
		toggle(POS, cp, rto);
		D->HASH ^= Zobrist(pi, fr) ^ Zobrist(cp, to) ^ Zobrist(pi, kto) ^ Zobrist(cp, rto);
	}
	else if (cp || (mv & FlagEP)) // capture: everything in the blast disappears
	{
		T = SqSet[fr] | SqSet[(mv & FlagEP) ? (to ^ 8) : to]
		    | (AttK[to] & POS->OCCUPIED & ~(wBitboardP | bBitboardP));
		for (; T; T &= (T - 1))
		{
			sq = BSF(T);
			p = POS->sq[sq];
			D->exp_sq[D->num_exp] = sq;
			D->exp_pi[D->num_exp++] = p;
			POS->sq[sq] = 0;
			toggle(POS, p, sq);
			D->HASH ^= Zobrist(p, sq);
			castle &= ~castle_lost(sq);
		}
		D->rev = 0;
	}
	else
	{
		POS->sq[fr] = 0;
		toggle(POS, pi, fr);
		D->HASH ^= Zobrist(pi, fr);
		if (pi == wEnumP || pi == bEnumP)
		{
			D->rev = 0;
			if (pi == wEnumP && (to - fr) == 16 && (WhiteEP[to & 7] & bBitboardP))
			{
				D->ep = (fr + to) >> 1;
				D->HASH ^= ZobristEP[D->ep & 7];
			}
			if (pi == bEnumP && (to - fr) == -16 && (BlackEP[to & 7] & wBitboardP))
			{
				D->ep = (fr + to) >> 1;
				D->HASH ^= ZobristEP[D->ep & 7];
			}
		}
		if (mv & (7 << 12)) /* prom */
			pi = (POS->wtm ? 0 : 7) + PROM(mv);
		POS->sq[to] = pi;
		toggle(POS, pi, to);
		D->HASH ^= Zobrist(pi, to);
	}
	if (castle != D->castle)
	{
		D->HASH ^= CastleHash(castle ^ D->castle);
		D->castle = castle;
	}
	POS->OCCUPIED = wBitboardOcc | bBitboardOcc;
	POS->wtm ^= 1;
}

boolean MakeMoveCheck(typePOS* POSITION, uint16 mv, boolean CHECK)
{
	int i;
	if (POSITION->DYN - POSITION->DYN_ROOT > MAX_DEPTH
		|| POSITION->DYN->rev > REV_LIMIT) // idiot check
	{
		return FALSE;
	}
	if (mv == 0xfedc)
		return MakeNullMove(POSITION);
	DoMove(POSITION, mv);
	if (DEBUG)
		Validate(POSITION);
	if (!CHECK)
		return TRUE;
	for (i = 4; i <= POSITION->DYN->rev; i += 2)
		if (((POSITION->DYN) - i)->HASH == POSITION->DYN->HASH)
		{
			UnmakeMove(POS, POS->DYN->mv, TRUE);
			return FALSE;
		}
	return TRUE;
}

boolean MakeNullMove(typePOS* POSITION)
{
	memcpy(POSITION->DYN + 1, POSITION->DYN, 16);
	POSITION->DYN++;
	POSITION->DYN->rev = 0;
	POSITION->DYN->mv = 0xfedc;
	POSITION->DYN->num_exp = 0;
	POSITION->DYN->ep = 0;
	POSITION->wtm ^= 1;
	POSITION->DYN->HASH ^= ZobristWTM;
	if (1 || DEBUG)
		Validate(POSITION);
	return TRUE;
}

////////////////////////////////////////////////////////////////////////

void UnmakeNullMove(typePOS* POSITION)
{
	POSITION->wtm ^= 1;
	POSITION->DYN--;
}

void UnmakeMove(typePOS* POSITION, uint16 mv, boolean DEL)
{
	typeDYNAMIC* D = POS->DYN;
	int fr, to, pi, i;
	if (mv == 0xfedc)
	{
		UnmakeNullMove(POSITION);
		goto END;
	}
	fr = FROM(mv);
	to = TO(mv);
	POS->wtm ^= 1;
	if (D->num_exp) // capture: put back the exploded pieces
	{
		for (i = 0; i < D->num_exp; i++)
		{
			POS->sq[D->exp_sq[i]] = D->exp_pi[i];
			toggle(POS, D->exp_pi[i], D->exp_sq[i]);
		}
	}
	else if (D->cp) // castling
	{
		int kto = castle_king_to(fr, to);
		int rto = castle_rook_to(fr, to);
		int rook = POS->sq[rto];
		pi = POS->sq[kto];
		POS->sq[kto] = POS->sq[rto] = 0;
		toggle(POS, pi, kto);
		toggle(POS, rook, rto);
		POS->sq[fr] = pi;
		POS->sq[to] = rook;
		toggle(POS, pi, fr);
		toggle(POS, rook, to);
	}
	else
	{
		pi = POS->sq[to];
		POS->sq[to] = 0;
		toggle(POS, pi, to);
		if (mv & (7 << 12))
			pi = POS->wtm ? wEnumP : bEnumP;
		POS->sq[fr] = pi;
		toggle(POS, pi, fr);
	}
	POS->OCCUPIED = wBitboardOcc | bBitboardOcc;
	POS->DYN--;
END:
	if (DEBUG)
		Validate(POSITION);
}

////////////////////////////////////////////////////////////////////////

static inline uint64 Attacks(typePOS* POS, int pi, int sq)
{
	if (pi == 2)
		return AttN[sq];
	if (pi == 3)
		return AttB(sq);
	if (pi == 4)
		return AttR(sq);
	if (pi == 5)
		return AttQ(sq);
	if (pi == 6)
		return AttK[sq];
	return 0ULL;
}

// Whether the square is attacked by the pieces of the side (kings can't capture) with occupancy O
static boolean Attacked(typePOS* POS, int sq, boolean by_white, uint64 O)
{
	uint64 P, BQ, RQ;
	int d = by_white ? 0 : 7;
	if (by_white)
		P = (((wBitboardP & ~FILEa) << 7) | ((wBitboardP & ~FILEh) << 9));
	else
		P = (((bBitboardP & ~FILEh) >> 7) | ((bBitboardP & ~FILEa) >> 9));
	if ((P & SqSet[sq]) || (AttN[sq] & POS->bitboard[d + wEnumN]))
		return TRUE;
	BQ = POS->bitboard[d + wEnumB] | POS->bitboard[d + wEnumQ];
	RQ = POS->bitboard[d + wEnumR] | POS->bitboard[d + wEnumQ];
	return (BQ && (AttBocc(sq, O) & BQ)) || (RQ && (AttRocc(sq, O) & RQ));
}

// Whether the side to move is in check: its king is attacked and doesn't touch the other king
boolean InCheck(typePOS* POS)
{
	uint64 K = POS->wtm ? wBitboardK : bBitboardK;
	uint64 OK = POS->wtm ? bBitboardK : wBitboardK;
	if (!K || !OK || (AttK[BSF(K)] & OK))
		return FALSE;
	return Attacked(POS, BSF(K), !POS->wtm, POS->OCCUPIED);
}

// Whether the move just made (by the side not to move) is legal: its own king hasn't exploded
// and is not in check, unless the opponent's king has exploded
static boolean LegalAfterMove(typePOS* POS)
{
	uint64 K = POS->wtm ? bBitboardK : wBitboardK;
	uint64 OK = POS->wtm ? wBitboardK : bBitboardK;
	if (!K)
		return FALSE;
	if (!OK || (AttK[BSF(K)] & OK))
		return TRUE;
	return !Attacked(POS, BSF(K), POS->wtm, POS->OCCUPIED);
}

// Castling with the rook on rook_sq; the king's path except its final square (checked as for
// any move) mustn't be attacked unless it touches the opponent's king
static uint16* GenCastling(typePOS* POS, uint16* ml, uint8 right, int rook_sq, uint64 empty)
{
	int d = POS->wtm ? 0 : 7;
	int ksq = (rook_sq & 070) + FE;
	int kto = castle_king_to(ksq, rook_sq);
	int step = (kto > ksq) ? 1 : -1;
	uint64 OK = POS->bitboard[7 - d + wEnumK];
	uint64 O = POS->OCCUPIED ^ SqSet[ksq];
	int s;
	if (!(POS->DYN->castle & right) || (POS->OCCUPIED & empty)
		|| POS->sq[ksq] != d + wEnumK || POS->sq[rook_sq] != d + wEnumR)
		return ml;
	for (s = ksq; s != kto; s += step)
		if (!(AttK[s] & OK) && Attacked(POS, s, !POS->wtm, O))
			return ml;
	*ml++ = (ksq << 6) | rook_sq;
	return ml;
}

static int GenPseudoMovesWhite(typePOS* POS, uint16* ml)
{
	int j, p, sq, to;
	int ep = POS->DYN->ep;
	uint16* u = ml;
	uint64 T, U;
	if (ep)
	{
		if (FILE(ep) != FA && POS->sq[ep - 9] == wEnumP)
			*ml++ = FlagEP | ((ep - 9) << 6) | (ep);
		if (FILE(ep) != FH && POS->sq[ep - 7] == wEnumP)
			*ml++ = FlagEP | ((ep - 7) << 6) | (ep);
	}
	T = ((wBitboardP & ~FILEa) << 7) & bBitboardOcc;
	while (T)
	{
		to = BSF(T);
		T &= (T - 1);
		if (to < A8)
			*ml++ = ((to - 7) << 6) | (to);
		else
			for (p = 2; p <= 5; p++)
				*ml++ = (p << 12) | ((to - 7) << 6) | (to);
	}
	T = ((wBitboardP & ~FILEh) << 9) & bBitboardOcc;
	while (T)
	{
		to = BSF(T);
		T &= (T - 1);
		if (to < A8)
			*ml++ = ((to - 9) << 6) | (to);
		else
			for (p = 2; p <= 5; p++)
				*ml++ = (p << 12) | ((to - 9) << 6) | (to);
	}
	T = (wBitboardP << 8) & ~POS->OCCUPIED;
	U = (T << 8) & ~POS->OCCUPIED & 0x00000000ff000000ULL;
	while (T)
	{
		to = BSF(T);
		T &= (T - 1);
		if (to < A8)
			*ml++ = ((to - 8) << 6) | (to);
		else
			for (p = 2; p <= 5; p++)
				*ml++ = (p << 12) | ((to - 8) << 6) | (to);
	}
	while (U)
	{
		to = BSF(U);
		U &= (U - 1);
		*ml++ = ((to - 16) << 6) | (to);
	}
	for (j = 2; j <= 6; j++)
		for (U = POSITION->bitboard[j]; U; U &= (U - 1))
		{
			sq = BSF(U);
			T = Attacks(POS, j, sq) & (j == wEnumK ? ~POS->OCCUPIED : ~wBitboardOcc);
			while (T)
			{
				to = BSF(T);
				T &= (T - 1);
				*ml++ = (sq << 6) | (to);
			}
		}
	ml = GenCastling(POS, ml, CastleWK, H1, SqSet[F1] | SqSet[G1]);
	ml = GenCastling(POS, ml, CastleWQ, A1, SqSet[B1] | SqSet[C1] | SqSet[D1]);
	return (int)(ml - u);
}

////////////////////////////////////////////////////////////////////////

static int GenPseudoMovesBlack(typePOS* POS, uint16* ml)
{
	int j, p, sq, to;
	int ep = POS->DYN->ep;
	uint16* u = ml;
	uint64 T, U;
	if (ep)
	{
		if (FILE(ep) != FA && POS->sq[ep + 7] == bEnumP)
			*ml++ = FlagEP | ((ep + 7) << 6) | (ep);
		if (FILE(ep) != FH && POS->sq[ep + 9] == bEnumP)
			*ml++ = FlagEP | ((ep + 9) << 6) | (ep);
	}
	T = ((bBitboardP & ~FILEh) >> 7) & wBitboardOcc;
	while (T)
	{
		to = BSF(T);
		T &= (T - 1);
		if (to > H1)
			*ml++ = ((to + 7) << 6) | (to);
		else
			for (p = 2; p <= 5; p++)
				*ml++ = (p << 12) | ((to + 7) << 6) | (to);
	}
	T = ((bBitboardP & ~FILEa) >> 9) & wBitboardOcc;
	while (T)
	{
		to = BSF(T);
		T &= (T - 1);
		if (to > H1)
			*ml++ = ((to + 9) << 6) | (to);
		else
			for (p = 2; p <= 5; p++)
				*ml++ = (p << 12) | ((to + 9) << 6) | (to);
	}
	T = (bBitboardP >> 8) & ~POS->OCCUPIED;
	U = (T >> 8) & ~POS->OCCUPIED & 0x000000ff00000000ULL;
	while (T)
	{
		to = BSF(T);
		T &= (T - 1);
		if (to > H1)
			*ml++ = ((to + 8) << 6) | (to);
		else
			for (p = 2; p <= 5; p++)
				*ml++ = (p << 12) | ((to + 8) << 6) | (to);
	}
	while (U)
	{
		to = BSF(U);
		U &= (U - 1);
		*ml++ = ((to + 16) << 6) | (to);
	}
	for (j = 2; j <= 6; j++)
		for (U = POSITION->bitboard[7 + j]; U; U &= (U - 1))
		{
			sq = BSF(U);
			T = Attacks(POS, j, sq) & (j == wEnumK ? ~POS->OCCUPIED : ~bBitboardOcc);
			while (T)
			{
				to = BSF(T);
				T &= (T - 1);
				*ml++ = (sq << 6) | (to);
			}
		}
	ml = GenCastling(POS, ml, CastleBK, H8, SqSet[F8] | SqSet[G8]);
	ml = GenCastling(POS, ml, CastleBQ, A8, SqSet[B8] | SqSet[C8] | SqSet[D8]);
	return (int)(ml - u);
}

int GenMoves(typePOS* POS, uint16* ml)
{
	uint16 pm[256];
	int i, n, u = 0;
	*ml = 0;
	if (!wBitboardK || !bBitboardK) // a king has exploded: the game is over
		return 0;
	n = POS->wtm ? GenPseudoMovesWhite(POS, pm) : GenPseudoMovesBlack(POS, pm);
	for (i = 0; i < n; i++)
	{
		DoMove(POS, pm[i]);
		if (LegalAfterMove(POS))
			ml[u++] = pm[i];
		UnmakeMove(POS, pm[i], TRUE);
	}
	ml[u] = 0;
	return u;
}

int GameResult(typePOS* POS, int u)
{
	if (!(POS->wtm ? wBitboardK : bBitboardK)) // the king has exploded
		return RESULT_LOSS;
	if (!(POS->wtm ? bBitboardK : wBitboardK))
		return RESULT_WIN;
	if (POS->OCCUPIED == (wBitboardK | bBitboardK)) // bare kings
		return RESULT_DRAW;
	if (u)
		return RESULT_NONE;
	return InCheck(POS) ? RESULT_LOSS : RESULT_DRAW; // checkmate or stalemate
}

////////////////////////////////////////////////////////////////////////

// #include <signal.h>
#ifndef SIGTRAP
#define SIGTRAP 5
#endif
void Validate(typePOS* POS)
{
	int sq, pi;
	uint64 O;
	uint64 Z = 0;
	uint64 T;
	boolean BAD = FALSE;
	for (sq = A1; sq <= H8; sq++)
	{
		pi = POS->sq[sq];
		if (pi)
		{
			if (!(POS->bitboard[pi] & SqSet[sq]))
			{
				BAD = TRUE;
				printf("sq:%c%c %d %llx\n", 'a' + (sq & 7), '1' + (sq >> 3), pi, POS->bitboard[pi]);
			}
			Z ^= Zobrist(pi, sq);
		}
	}
	for (pi = 1; pi <= 13; pi++)
	{
		if (pi == 7)
			continue;
		T = POS->bitboard[pi];
		while (T)
		{
			sq = BSF(T);
			T &= (T - 1);
			if (POS->sq[sq] != pi)
			{
				BAD = TRUE;
				printf("bb:%llx %d %c%c\n", POS->bitboard[pi], pi, 'a' + (sq & 7), '1' + (sq >> 3));
			}
		}
	}
	if (POSITION->wtm)
		Z ^= ZobristWTM;
	if (POSITION->DYN->ep)
		Z ^= ZobristEP[POSITION->DYN->ep & 7];
	Z ^= CastleHash(POSITION->DYN->castle);
	if (0 && Z != POS->DYN->HASH) // if 0
	{
		BAD = TRUE;
		printf("Z:%llx HASH:%llx\n", Z, POS->DYN->HASH);
	}
	if (POS->OCCUPIED != (wBitboardOcc | bBitboardOcc))
	{
		BAD = TRUE;
		printf("O:%llx w:%llx b:%llx\n", POS->OCCUPIED, wBitboardOcc, bBitboardOcc);
	}
	O = 0;
	for (pi = 1; pi <= 6; pi++)
		O |= POSITION->bitboard[pi];
	if (O != wBitboardOcc)
	{
		BAD = TRUE;
		printf("Ow:%llx %llx\n", O, wBitboardOcc);
	}
	O = 0;
	for (pi = 1; pi <= 6; pi++)
		O |= POSITION->bitboard[pi + 7];
	if (O != bBitboardOcc)
	{
		BAD = TRUE;
		printf("Ob:%llx %llx\n", O, bBitboardOcc);
	}
	if (BAD)
	{
		raise(SIGTRAP);
	}
}
