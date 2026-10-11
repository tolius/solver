#ifndef _ANTICHESS_TB_API_H_
#define _ANTICHESS_TB_API_H_

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

	// C API for LosingLoeser in the variant of the build (ANTI or ATOMIC). The Solver
	// initialises the tablebases itself (init_EGTB()); the probe returns 0 (dtw: plies to
	// win > 0 or to lose < 0 for the side to move), 1 or 2 (draw) or < 0 (not probed).
#ifdef ATOMIC
	int atomic_tb_probe_dtw(const int* white_squares, const int* white_pieces, size_t num_white_pieces,
	                        const int* black_squares, const int* black_pieces, size_t num_black_pieces,
	                        int side_to_move, int ep_square, int* dtw);
#else
	int antichess_tb_init();
	int antichess_tb_num_tbs();
	int antichess_tb_add_path(const char* path, size_t path_len);
	int antichess_tb_probe_dtw(const int* white_squares, const int* white_pieces, size_t num_white_pieces,
	                           const int* black_squares, const int* black_pieces, size_t num_black_pieces,
	                           int side_to_move, int ep_square, int* dtw);
#endif

#ifdef __cplusplus
} // extern "C"
#endif

#endif
