# Deepfish

Deepfish is an experimental UCI-compatible chess engine written in modern C++20. It is being developed as a serious engine project: correctness and repeatable testing come before strength claims.

**Reality check:** no chess engine can be guaranteed never to lose. Playing strength must be measured through reproducible games, tactical suites, and rating tests.

## Current features

- 0x88 board representation and FEN position loading
- Legal move generation, including castling, en passant, and all four promotions
- Perft self-tests for the initial position, Kiwipete, an en-passant endgame, and a castling/promotion position
- Iterative-deepening negamax search with alpha-beta pruning and aspiration windows
- Quiescence search, transposition table, Zobrist hashing, move ordering, killer moves, history heuristic, late-move reductions, and null-move pruning
- Basic material and positional evaluation, bishop pair, doubled-pawn and isolated-pawn terms
- UCI commands: uci, isready, ucinewgame, position, go depth, go movetime, clock controls, stop, and quit

## Build

Requirements: a C++20 compiler and CMake 3.16 or newer.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release

## Test

    ctest --test-dir build --output-on-failure
    ./build/deepfish --selftest

## Run

    ./build/deepfish

Deepfish speaks UCI over standard input/output and can be connected to a compatible chess GUI. Example commands:

    uci
    isready
    position startpos
    go depth 8

For a quick move-generation check:

    ./build/deepfish --perft 4

## Development priorities

1. Expand correctness coverage with more special-move edge cases and sanitizer runs.
2. Improve evaluation with tapered king safety, passed-pawn evaluation, mobility, and piece-square tables.
3. Improve search with principal-variation search, better pruning, and more efficient move generation.
4. Add benchmark suites and self-play matches before making playing-strength claims.
5. Consider Syzygy tablebase support and an opening book after the core is stable.

## License

MIT. See LICENSE.
