# Solver

Solver is a graphical user interface for solving [antichess](https://en.wikipedia.org/wiki/Antichess) openings. Priority is placed on minimising the winning length over reducing the number of nodes. Some results are available [here](https://antichess.onrender.com/). The program was originally written in Python. This version is a conversion of existing code into C++.

How to use the program is described [here](https://github.com/tolius/solver/wiki).

The following libraries/modules/components are used in the program:
- [Qt 5.15.2](https://download.qt.io/archive/qt/5.15/5.15.2/)
- [Cute Chess 1.3.1](https://github.com/cutechess/cutechess/releases/tag/v1.3.1) (modified)
- [Fairy-Stockfish](https://github.com/fairy-stockfish/Fairy-Stockfish/tree/9f778da667f6e07dae1e85d3e2ea204fc6dee94d) (modified)
- [Multi-Variant Stockfish](https://github.com/ddugovic/Stockfish/tree/146269195b1b6a5e9d1121d9fd5767668a48a2a6) (modified)
- [Library to query Watkins proof tables](https://github.com/niklasf/antichess-tree-server/tree/097dbbce7253151813b06d2e1ad0861ac4e5864f) (modified)
- [LosingLoeser by Mark Watkins](https://magma.maths.usyd.edu.au/~watkins/LOSING_CHESS/CombinedJan05.tar) (modified)
- QSS templates of [DevSec Studio](https://qss-stock.devsecstudio.com/templates.php) (modified)
- QSS templates of [GTRONICK](https://github.com/GTRONICK/QSS/blob/master/MaterialDark.qss) (modified)
- Dictzip from [dictd 1.12.1](https://sourceforge.net/projects/dict/) with [Tvangeste's tweaks](https://github.com/Tvangeste/dictzip-win32/tree/bb996c999e9f437b1abb98d941a0a7a98ba82f67) (modified)
- [zlib-ng 2.3.3](https://github.com/zlib-ng/zlib-ng/tree/2.3.3)

## Installation

### Binaries

See the [Releases](https://github.com/tolius/solver/releases) page.

### Building from source

Solver requires Qt 5.14 or greater, a compiler with C++17 support, and CMake. With Qt 5 and a recent MSVC (VS 2026), whose standard library no longer has the `stdext` iterators that the Qt 5 headers use, CMake force-includes a small replacement (`projects/qt5_stdext_shim.h`).
[Fairy-Stockfish](https://github.com/tolius/fairy-stockfish-egtb) with support of DTW antichess and atomic endgame tablebases is supposed to be used as an engine.

The variant is chosen at compile time with the CMake option `SOLVER_VARIANT`: `ANTI` (antichess, default, `solver_antichess.exe`) or `ATOMIC` (atomic, `solver_atomic.exe`). An atomic build uses `.at2` tablebases, an engine built with `EGTB_VARIANT=ATOMIC` (its name contains "atomic") and `atomic-*.nnue` files, keeps its settings separately ("Solver Atomic"), has no Watkins proof tables and uses an atomic version of LosingLoeser (`losingloeser_atomic`).

### Endgame tablebase files

Endgame tablebase files are available on request. The antichess 2-4-piece tablebase consists of 714 files of 500MB in size. The atomic build uses the complete 3-5-piece tablebase (145 files). The efficiency of the program is greatly reduced if you do not use the complete tablebase (antichess: at least 4 pieces, atomic: 5 pieces) with DTW (Depth To Win) metric. Other metrics are not supported.

## License

Solver is released under the GPLv3+ license except for the components in the `projects/lib/components`, `projects/gui/components`, and `projects/gui/res/styles` directories which are released under the MIT License.

## Credits

Solver is written by Tolius.
