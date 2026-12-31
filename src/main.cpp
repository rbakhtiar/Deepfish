#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace deepfish {

constexpr int INF = 32000;
constexpr int MATE = 30000;
constexpr int MAX_PLY = 128;
constexpr std::string_view START_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

enum Side : int { BLACK = -1, WHITE = 1 };
enum Castle : int { WK = 1, WQ = 2, BK = 4, BQ = 8 };
enum MoveFlag : int { QUIET = 0, EN_PASSANT = 1, CASTLING = 2, DOUBLE_PUSH = 4 };

struct Move {
    int from = -1;
    int to = -1;
    char promotion = 0;
    int flags = QUIET;
    friend bool operator==(const Move&, const Move&) = default;
};

struct Zobrist {
    std::array<std::array<std::uint64_t, 128>, 12> piece{};
    std::array<std::uint64_t, 16> castle{};
    std::array<std::uint64_t, 8> ep{};
    std::uint64_t side = 0;

    Zobrist() {
        std::uint64_t seed = 0xD33F15A7C0FFEEULL;
        auto next = [&seed]() {
            seed += 0x9E3779B97F4A7C15ULL;
            std::uint64_t z = seed;
            z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
            z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
            return z ^ (z >> 31U);
        };
        for (auto& row : piece) for (auto& value : row) value = next();
        for (auto& value : castle) value = next();
        for (auto& value : ep) value = next();
        side = next();
    }
};

const Zobrist ZOBRIST{};
constexpr std::array<char, 12> PIECES = {'P','N','B','R','Q','K','p','n','b','r','q','k'};
constexpr std::array<int, 12> MATERIAL = {100, 320, 335, 500, 950, 0, 100, 320, 335, 500, 950, 0};
constexpr std::array<int, 8> KNIGHT_DIRS = {-33,-31,-18,-14,14,18,31,33};
constexpr std::array<int, 4> BISHOP_DIRS = {-17,-15,15,17};
constexpr std::array<int, 4> ROOK_DIRS = {-16,-1,1,16};
constexpr std::array<int, 8> KING_DIRS = {-17,-16,-15,-1,1,15,16,17};

bool onBoard(int sq) { return sq >= 0 && sq < 128 && (sq & 0x88) == 0; }
int fileOf(int sq) { return sq & 7; }
int rankOf(int sq) { return 7 - (sq >> 4); }

std::string squareName(int sq) {
    if (!onBoard(sq)) return "--";
    std::string out = "a1";
    out[0] = static_cast<char>('a' + fileOf(sq));
    out[1] = static_cast<char>('1' + rankOf(sq));
    return out;
}

int parseSquare(const std::string& s) {
    if (s.size() != 2 || s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8') return -1;
    return (7 - (s[1] - '1')) * 16 + (s[0] - 'a');
}

int pieceSide(char p) {
    if (p == '.') return 0;
    return p >= 'A' && p <= 'Z' ? WHITE : BLACK;
}

int pieceIndex(char p) {
    for (int i = 0; i < static_cast<int>(PIECES.size()); ++i)
        if (PIECES[static_cast<std::size_t>(i)] == p) return i;
    return -1;
}

int pieceValue(char p) {
    const int i = pieceIndex(p);
    return i < 0 ? 0 : MATERIAL[static_cast<std::size_t>(i)];
}

char promotionPiece(char p, int side) {
    p = static_cast<char>(std::tolower(static_cast<unsigned char>(p)));
    return side == WHITE ? static_cast<char>(std::toupper(static_cast<unsigned char>(p))) : p;
}

struct Board {
    std::array<char, 128> squares{};
    int side = WHITE;
    int castle = WK | WQ | BK | BQ;
    int ep = -1;
    int halfmove = 0;
    int fullmove = 1;
    std::uint64_t hash = 0;
    std::vector<std::uint64_t> history;

    Board() { setFen(std::string(START_FEN)); }

    bool setFen(const std::string& fen) {
        std::istringstream in(fen);
        std::string placement, active, castling, enPassant;
        int half = 0, full = 1;
        if (!(in >> placement >> active >> castling >> enPassant)) return false;
        in >> half >> full;
        squares.fill('.');
        int rank = 0, file = 0;
        for (char c : placement) {
            if (c == '/') {
                if (file != 8 || rank >= 7) return false;
                ++rank;
                file = 0;
                continue;
            }
            if (c >= '1' && c <= '8') {
                file += c - '0';
                if (file > 8) return false;
                continue;
            }
            if (pieceIndex(c) < 0 || file >= 8 || rank >= 8) return false;
            squares[static_cast<std::size_t>(rank * 16 + file)] = c;
            ++file;
        }
        if (rank != 7 || file != 8) return false;
        if (active == "w") side = WHITE;
        else if (active == "b") side = BLACK;
        else return false;
        castle = 0;
        if (castling != "-") {
            for (char c : castling) {
                if (c == 'K') castle |= WK;
                else if (c == 'Q') castle |= WQ;
                else if (c == 'k') castle |= BK;
                else if (c == 'q') castle |= BQ;
                else return false;
            }
        }
        ep = enPassant == "-" ? -1 : parseSquare(enPassant);
        if (enPassant != "-" && ep < 0) return false;
        halfmove = std::max(0, half);
        fullmove = std::max(1, full);
        if (kingSquare(WHITE) < 0 || kingSquare(BLACK) < 0) return false;
        hash = computeHash();
        history.clear();
        history.push_back(hash);
        return true;
    }

    int kingSquare(int color) const {
        const char king = color == WHITE ? 'K' : 'k';
        for (int sq = 0; sq < 128; ++sq)
            if (onBoard(sq) && squares[static_cast<std::size_t>(sq)] == king) return sq;
        return -1;
    }

    std::uint64_t computeHash() const {
        std::uint64_t h = 0;
        for (int sq = 0; sq < 128; ++sq) {
            if (!onBoard(sq)) { sq += 7; continue; }
            const int idx = pieceIndex(squares[static_cast<std::size_t>(sq)]);
            if (idx >= 0)
                h ^= ZOBRIST.piece[static_cast<std::size_t>(idx)][static_cast<std::size_t>(sq)];
        }
        h ^= ZOBRIST.castle[static_cast<std::size_t>(castle & 15)];
        if (ep >= 0) h ^= ZOBRIST.ep[static_cast<std::size_t>(fileOf(ep))];
        if (side == BLACK) h ^= ZOBRIST.side;
        return h;
    }

    bool isAttacked(int target, int by) const {
        if (!onBoard(target)) return false;
        for (int from = 0; from < 128; ++from) {
            if (!onBoard(from)) { from += 7; continue; }
            const char p = squares[static_cast<std::size_t>(from)];
            if (pieceSide(p) != by) continue;
            const char kind = static_cast<char>(std::tolower(static_cast<unsigned char>(p)));
            if (kind == 'p') {
                if (target == from - 16 * by - 1 || target == from - 16 * by + 1) return true;
            } else if (kind == 'n') {
                for (int d : KNIGHT_DIRS) if (from + d == target) return true;
            } else if (kind == 'k') {
                for (int d : KING_DIRS) if (from + d == target) return true;
            } else {
                const int count = kind == 'q' ? 8 : 4;
                for (int j = 0; j < count; ++j) {
                    int d = 0;
                    if (kind == 'b') d = BISHOP_DIRS[static_cast<std::size_t>(j)];
                    else if (kind == 'r') d = ROOK_DIRS[static_cast<std::size_t>(j)];
                    else d = j < 4 ? BISHOP_DIRS[static_cast<std::size_t>(j)]
                                   : ROOK_DIRS[static_cast<std::size_t>(j-4)];
                    for (int to = from + d; onBoard(to); to += d) {
                        if (to == target) return true;
                        if (squares[static_cast<std::size_t>(to)] != '.') break;
                    }
                }
            }
        }
        return false;
    }

    bool inCheck(int color) const {
        const int king = kingSquare(color);
        return king >= 0 && isAttacked(king, -color);
    }

    void makeMove(const Move& m) {
        const char moving = squares[static_cast<std::size_t>(m.from)];
        const char captured = squares[static_cast<std::size_t>(m.to)];
        squares[static_cast<std::size_t>(m.from)] = '.';
        squares[static_cast<std::size_t>(m.to)] = m.promotion ? promotionPiece(m.promotion, side) : moving;
        if (m.flags & EN_PASSANT) squares[static_cast<std::size_t>(m.to + 16 * side)] = '.';
        if (m.flags & CASTLING) {
            const int rookFrom = m.to > m.from ? m.from + 3 : m.from - 4;
            const int rookTo = m.to > m.from ? m.from + 1 : m.from - 1;
            squares[static_cast<std::size_t>(rookTo)] = squares[static_cast<std::size_t>(rookFrom)];
            squares[static_cast<std::size_t>(rookFrom)] = '.';
        }
        if (moving == 'K') castle &= ~(WK | WQ);
        if (moving == 'k') castle &= ~(BK | BQ);
        if (moving == 'R') {
            if (m.from == 119) castle &= ~WK;
            if (m.from == 112) castle &= ~WQ;
        }
        if (moving == 'r') {
            if (m.from == 7) castle &= ~BK;
            if (m.from == 0) castle &= ~BQ;
        }
        if (captured == 'R') {
            if (m.to == 119) castle &= ~WK;
            if (m.to == 112) castle &= ~WQ;
        }
        if (captured == 'r') {
            if (m.to == 7) castle &= ~BK;
            if (m.to == 0) castle &= ~BQ;
        }
        ep = (m.flags & DOUBLE_PUSH) ? (m.from + m.to) / 2 : -1;
        halfmove = (std::tolower(static_cast<unsigned char>(moving)) == 'p' ||
                    captured != '.' || (m.flags & EN_PASSANT)) ? 0 : halfmove + 1;
        if (side == BLACK) ++fullmove;
        side = -side;
        hash = computeHash();
        history.push_back(hash);
    }

    void makeNullMove() {
        ep = -1;
        ++halfmove;
        if (side == BLACK) ++fullmove;
        side = -side;
        hash = computeHash();
        history.push_back(hash);
    }

    std::vector<Move> pseudoMoves() const {
        std::vector<Move> out;
        out.reserve(48);
        auto add = [&out, this](int from, int to, int flags = QUIET) {
            const char p = squares[static_cast<std::size_t>(from)];
            const char target = squares[static_cast<std::size_t>(to)];
            if (pieceSide(target) == side ||
                std::tolower(static_cast<unsigned char>(target)) == 'k') return;
            const char kind = static_cast<char>(std::tolower(static_cast<unsigned char>(p)));
            if (kind == 'p' && (to >> 4) == (side == WHITE ? 0 : 7)) {
                for (char promo : {'q','r','b','n'}) out.push_back({from,to,promo,flags});
            } else out.push_back({from,to,0,flags});
        };

        for (int from = 0; from < 128; ++from) {
            if (!onBoard(from)) { from += 7; continue; }
            const char p = squares[static_cast<std::size_t>(from)];
            if (pieceSide(p) != side) continue;
            const char kind = static_cast<char>(std::tolower(static_cast<unsigned char>(p)));
            if (kind == 'p') {
                const int one = from - 16 * side;
                if (onBoard(one) && squares[static_cast<std::size_t>(one)] == '.') {
                    add(from, one);
                    const int startRank = side == WHITE ? 6 : 1;
                    const int two = one - 16 * side;
                    if ((from >> 4) == startRank && squares[static_cast<std::size_t>(two)] == '.')
                        add(from, two, DOUBLE_PUSH);
                }
                for (int df : {-1,1}) {
                    const int to = one + df;
                    if (!onBoard(to)) continue;
                    if (pieceSide(squares[static_cast<std::size_t>(to)]) == -side) add(from, to);
                    else if (to == ep && squares[static_cast<std::size_t>(to)] == '.')
                        add(from, to, EN_PASSANT);
                }
            } else if (kind == 'n') {
                for (int d : KNIGHT_DIRS) {
                    const int to = from + d;
                    if (onBoard(to)) add(from, to);
                }
            } else if (kind == 'k') {
                for (int d : KING_DIRS) {
                    const int to = from + d;
                    if (onBoard(to)) add(from, to);
                }
                const int home = side == WHITE ? 116 : 4;
                const char rook = side == WHITE ? 'R' : 'r';
                const int kingBit = side == WHITE ? WK : BK;
                const int queenBit = side == WHITE ? WQ : BQ;
                if (from == home && !inCheck(side)) {
                    if ((castle & kingBit) && squares[static_cast<std::size_t>(home+3)] == rook &&
                        squares[static_cast<std::size_t>(home+1)] == '.' &&
                        squares[static_cast<std::size_t>(home+2)] == '.' &&
                        !isAttacked(home+1,-side) && !isAttacked(home+2,-side))
                        add(from,home+2,CASTLING);
                    if ((castle & queenBit) && squares[static_cast<std::size_t>(home-4)] == rook &&
                        squares[static_cast<std::size_t>(home-1)] == '.' &&
                        squares[static_cast<std::size_t>(home-2)] == '.' &&
                        squares[static_cast<std::size_t>(home-3)] == '.' &&
                        !isAttacked(home-1,-side) && !isAttacked(home-2,-side))
                        add(from,home-2,CASTLING);
                }
            } else {
                auto slide = [&](const auto& dirs) {
                    for (int d : dirs) for (int to = from + d; onBoard(to); to += d) {
                        if (pieceSide(squares[static_cast<std::size_t>(to)]) == side) break;
                        add(from,to);
                        if (squares[static_cast<std::size_t>(to)] != '.') break;
                    }
                };
                if (kind == 'b' || kind == 'q') slide(BISHOP_DIRS);
                if (kind == 'r' || kind == 'q') slide(ROOK_DIRS);
            }
        }
        return out;
    }

    std::vector<Move> legalMoves() const {
        std::vector<Move> legal;
        for (const Move& m : pseudoMoves()) {
            Board next = *this;
            next.makeMove(m);
            if (!next.inCheck(side)) legal.push_back(m);
        }
        return legal;
    }

    bool isInsufficientMaterial() const {
        int minors = 0;
        int bishops = 0;
        int bishopColor = -1;
        for (int sq = 0; sq < 128; ++sq) {
            if (!onBoard(sq)) { sq += 7; continue; }
            const char p = squares[static_cast<std::size_t>(sq)];
            const char k = static_cast<char>(std::tolower(static_cast<unsigned char>(p)));
            if (p == '.' || k == 'k') continue;
            if (k == 'p' || k == 'q' || k == 'r') return false;
            ++minors;
            if (k == 'b') {
                ++bishops;
                const int color = (fileOf(sq) + rankOf(sq)) & 1;
                if (bishopColor < 0) bishopColor = color;
                else if (bishopColor != color) bishopColor = 2;
            }
        }
        return minors == 0 || (minors == 1 && (bishops == 1 || minors == 1)) ||
               (bishops == minors && bishopColor != 2);
    }

    bool isRepetition(int required = 3) const {
        int count = 0;
        const int earliest = std::max(0, static_cast<int>(history.size()) - 1 - halfmove);
        for (int i = static_cast<int>(history.size()) - 1; i >= earliest; --i)
            if (history[static_cast<std::size_t>(i)] == hash && ++count >= required) return true;
        return false;
    }

    bool isDraw() const {
        return halfmove >= 100 || isRepetition() || isInsufficientMaterial();
    }
};

std::string moveToUci(const Move& m) {
    std::string s = squareName(m.from) + squareName(m.to);
    if (m.promotion) s += static_cast<char>(std::tolower(static_cast<unsigned char>(m.promotion)));
    return s;
}

std::optional<Move> parseUciMove(const Board& board, const std::string& token) {
    for (const Move& m : board.legalMoves()) if (moveToUci(m) == token) return m;
    return std::nullopt;
}

int evaluate(const Board& b) {
    int score = 0;
    std::array<std::array<int,8>,2> pawnFiles{};
    std::array<int,2> bishopCount{};
    std::array<int,2> rookCount{};
    std::array<int,2> kingSquare{{-1,-1}};

    // Material, piece activity, pawn structure and piece placement.
    for (int sq = 0; sq < 128; ++sq) {
        if (!onBoard(sq)) { sq += 7; continue; }
        const char p = b.squares[static_cast<std::size_t>(sq)];
        if (p == '.') continue;
        const int color = pieceSide(p);
        const int ci = color == WHITE ? 0 : 1;
        const char kind = static_cast<char>(std::tolower(static_cast<unsigned char>(p)));
        const int file = fileOf(sq);
        const int rank = color == WHITE ? 7 - (sq >> 4) : (sq >> 4);
        const int center = 7 - (std::abs(2*file-7) + std::abs(2*rank-7));
        int positional = 0;

        if (kind == 'p') {
            positional = rank * 10 + center * 3;
            ++pawnFiles[static_cast<std::size_t>(ci)][static_cast<std::size_t>(file)];
        } else if (kind == 'n') {
            positional = center * 9 - (rank == 0 ? 12 : 0);
        } else if (kind == 'b') {
            positional = center * 5 + rank * 2;
            ++bishopCount[static_cast<std::size_t>(ci)];
        } else if (kind == 'r') {
            positional = rank * 3;
            ++rookCount[static_cast<std::size_t>(ci)];
        } else if (kind == 'q') {
            positional = center * 3;
        } else if (kind == 'k') {
            kingSquare[static_cast<std::size_t>(ci)] = sq;
            // Keep the king sheltered in the opening, activate it in endings.
            positional = b.halfmove < 40 ? -center * 7 : center * 8;
        }
        score += color * (pieceValue(p) + positional);
    }

    if (bishopCount[0] >= 2) score += 32;
    if (bishopCount[1] >= 2) score -= 32;

    // Pawn structure: doubled/isolated pawns and passed-pawn races.
    for (int ci = 0; ci < 2; ++ci) {
        const int color = ci == 0 ? WHITE : BLACK;
        for (int f = 0; f < 8; ++f) {
            const int count = pawnFiles[static_cast<std::size_t>(ci)][static_cast<std::size_t>(f)];
            if (count > 1) score -= color * 15 * (count - 1);
            if (count > 0) {
                const bool left = f > 0 && pawnFiles[static_cast<std::size_t>(ci)][static_cast<std::size_t>(f-1)] > 0;
                const bool right = f < 7 && pawnFiles[static_cast<std::size_t>(ci)][static_cast<std::size_t>(f+1)] > 0;
                if (!left && !right) score -= color * 12 * count;
            }
        }

        for (int sq = 0; sq < 128; ++sq) {
            if (!onBoard(sq)) { sq += 7; continue; }
            const char p = b.squares[static_cast<std::size_t>(sq)];
            if (p == '.' || pieceSide(p) != color ||
                std::tolower(static_cast<unsigned char>(p)) != 'p') continue;
            const int f = fileOf(sq);
            const int r = rankOf(sq);
            bool passed = true;
            for (int enemySq = 0; enemySq < 128 && passed; ++enemySq) {
                if (!onBoard(enemySq)) { enemySq += 7; continue; }
                const char enemy = b.squares[static_cast<std::size_t>(enemySq)];
                if (enemy == '.' || pieceSide(enemy) != -color ||
                    std::tolower(static_cast<unsigned char>(enemy)) != 'p') continue;
                const int ef = fileOf(enemySq);
                const int er = rankOf(enemySq);
                if (std::abs(ef-f) <= 1 && (color == WHITE ? er < r : er > r))
                    passed = false;
            }
            if (passed) {
                const int advance = color == WHITE ? 7-r : r;
                constexpr std::array<int,8> bonus = {0,4,10,20,36,60,95,0};
                score += color * bonus[static_cast<std::size_t>(std::clamp(advance,0,7))];
            }
        }
    }

    // Rooks benefit from open and semi-open files.
    for (int sq = 0; sq < 128; ++sq) {
        if (!onBoard(sq)) { sq += 7; continue; }
        const char p = b.squares[static_cast<std::size_t>(sq)];
        if (p == '.' || std::tolower(static_cast<unsigned char>(p)) != 'r') continue;
        const int color = pieceSide(p);
        const int f = fileOf(sq);
        const int own = pawnFiles[static_cast<std::size_t>(color == WHITE ? 0 : 1)][static_cast<std::size_t>(f)];
        const int enemy = pawnFiles[static_cast<std::size_t>(color == WHITE ? 1 : 0)][static_cast<std::size_t>(f)];
        if (own == 0 && enemy == 0) score += color * 22;
        else if (own == 0) score += color * 12;
        const int seventhRank = color == WHITE ? 1 : 6;
        if (rankOf(sq) == seventhRank) score += color * 18;
    }

    // A small king-shield bonus discourages exposing the king too early.
    if (b.halfmove < 40) {
        for (int ci = 0; ci < 2; ++ci) {
            const int king = kingSquare[static_cast<std::size_t>(ci)];
            if (king < 0) continue;
            const int color = ci == 0 ? WHITE : BLACK;
            const int forward = color == WHITE ? -16 : 16;
            for (int df = -1; df <= 1; ++df) {
                const int sq = king + forward + df;
                if (onBoard(sq) && b.squares[static_cast<std::size_t>(sq)] ==
                    (color == WHITE ? 'P' : 'p')) score += color * 9;
            }
        }
    }

    // Tempo helps the side to move choose active continuations.
    score += b.side * 8;
    return b.side * score;
}

std::uint64_t perft(Board& b, int depth) {
    if (depth == 0) return 1;
    const auto moves = b.legalMoves();
    if (depth == 1) return static_cast<std::uint64_t>(moves.size());
    std::uint64_t nodes = 0;
    for (const Move& m : moves) {
        Board next = b;
        next.makeMove(m);
        nodes += perft(next, depth - 1);
    }
    return nodes;
}

struct TTEntry {
    std::uint64_t key = 0;
    Move best{};
    int score = 0;
    int depth = -1;
    int bound = 0;
};

struct SearchLimits {
    int depth = 64;
    std::uint64_t nodes = 0;
    int moveTimeMs = 0;
    int whiteTimeMs = 0;
    int blackTimeMs = 0;
    int whiteIncMs = 0;
    int blackIncMs = 0;
    int movesToGo = 0;
    bool infinite = false;
};

struct SearchInfo {
    int depth = 0;
    int score = 0;
    std::uint64_t nodes = 0;
    std::int64_t timeMs = 0;
    std::vector<Move> pv;
};

struct SearchResult {
    Move best{};
    bool hasBest = false;
    SearchInfo info{};
};

class Search {
public:
    using InfoCallback = void(*)(const SearchInfo&);

    Search(std::atomic_bool& stopFlag, const SearchLimits& searchLimits,
           int hashMb, InfoCallback infoCallback)
        : stop(stopFlag), limits(searchLimits), callback(infoCallback) {
        const std::size_t desired = static_cast<std::size_t>(std::max(1,hashMb)) * 1024U * 1024U / sizeof(TTEntry);
        table.reserve(std::min<std::size_t>(desired, 700000));
        start = Clock::now();
        if (limits.moveTimeMs > 0)
            deadline = start + std::chrono::milliseconds(std::max(1,limits.moveTimeMs-10));
    }

    SearchResult run(Board root) {
        SearchResult result;
        const auto rootMoves = root.legalMoves();
        if (rootMoves.empty()) return result;
        result.best = rootMoves.front();
        result.hasBest = true;
        int previousScore = 0;
        for (int depth = 1; depth <= std::clamp(limits.depth,1,MAX_PLY-1); ++depth) {
            if (stop.load()) break;
            currentPv.clear();
            const int alpha = depth >= 4 ? previousScore - 35 : -INF;
            const int beta = depth >= 4 ? previousScore + 35 : INF;
            int score = searchRoot(root,rootMoves,depth,alpha,beta);
            if (!stop.load() && (score <= alpha || score >= beta)) {
                currentPv.clear();
                score = searchRoot(root,rootMoves,depth,-INF,INF);
            }
            if (stop.load()) break;
            previousScore = score;
            if (!currentPv.empty()) result.best = currentPv.front();
            result.info.depth = depth;
            result.info.score = score;
            result.info.nodes = nodes;
            result.info.timeMs = elapsedMs();
            result.info.pv = currentPv;
            if (callback) callback(result.info);
            if (std::abs(score) > MATE - MAX_PLY) break;
            if (limits.nodes && nodes >= limits.nodes) break;
            if (limits.moveTimeMs > 0 && elapsedMs() >= limits.moveTimeMs - 10) break;
            if (deadline && Clock::now() >= *deadline) break;
        }
        result.info.nodes = nodes;
        result.info.timeMs = elapsedMs();
        return result;
    }

private:
    using Clock = std::chrono::steady_clock;
    std::atomic_bool& stop;
    SearchLimits limits;
    InfoCallback callback;
    std::unordered_map<std::uint64_t,TTEntry> table;
    std::array<std::array<Move,2>,MAX_PLY> killers{};
    int historyHeuristic[2][128][128]{};
    std::array<std::array<Move,MAX_PLY>,MAX_PLY> pvTable{};
    std::array<int,MAX_PLY> pvLength{};
    std::vector<Move> currentPv;
    std::uint64_t nodes = 0;
    Clock::time_point start{};
    std::optional<Clock::time_point> deadline;

    std::int64_t elapsedMs() const {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count();
    }

    bool timeUp() {
        if (stop.load()) return true;
        if ((nodes & 1023U) == 0U) {
            if (limits.nodes && nodes >= limits.nodes) { stop.store(true); return true; }
            if (limits.moveTimeMs > 0 && elapsedMs() >= limits.moveTimeMs - 10) {
                stop.store(true);
                return true;
            }
            if (deadline && Clock::now() >= *deadline) { stop.store(true); return true; }
        }
        return false;
    }

    int scoreToTT(int score, int ply) const {
        if (score > MATE-MAX_PLY) return score + ply;
        if (score < -MATE+MAX_PLY) return score - ply;
        return score;
    }

    int scoreFromTT(int score, int ply) const {
        if (score > MATE-MAX_PLY) return score - ply;
        if (score < -MATE+MAX_PLY) return score + ply;
        return score;
    }

    int moveOrderScore(const Board& b, const Move& m, const Move& ttMove, int ply) const {
        if (m == ttMove) return 2'000'000;
        const char moving = b.squares[static_cast<std::size_t>(m.from)];
        const char captured = (m.flags & EN_PASSANT) ?
            (b.side == WHITE ? 'p' : 'P') : b.squares[static_cast<std::size_t>(m.to)];
        if (m.promotion) return 1'500'000 + pieceValue(promotionPiece(m.promotion,b.side));
        if (captured != '.') return 1'000'000 + pieceValue(captured)*10 - pieceValue(moving);
        if (ply < MAX_PLY && m == killers[static_cast<std::size_t>(ply)][0]) return 900'000;
        if (ply < MAX_PLY && m == killers[static_cast<std::size_t>(ply)][1]) return 800'000;
        return historyHeuristic[b.side == WHITE ? 0 : 1][m.from][m.to];
    }

    int quiescence(Board& b, int alpha, int beta, int ply) {
        if (timeUp()) return evaluate(b);
        ++nodes;
        if (b.halfmove >= 100 || b.isRepetition() || b.isInsufficientMaterial()) return 0;
        const bool check = b.inCheck(b.side);
        if (!check) {
            const int standPat = evaluate(b);
            if (standPat >= beta) return beta;
            if (standPat > alpha) alpha = standPat;
        }
        const auto moves = b.legalMoves();
        if (moves.empty()) return check ? -MATE + ply : 0;
        std::vector<std::pair<int,Move>> ordered;
        ordered.reserve(moves.size());
        for (const Move& m : moves) {
            const char target = b.squares[static_cast<std::size_t>(m.to)];
            if (check || target != '.' || m.promotion || (m.flags & EN_PASSANT))
                ordered.push_back({moveOrderScore(b,m,Move{},ply),m});
        }
        std::stable_sort(ordered.begin(),ordered.end(),
            [](const auto& a,const auto& c){ return a.first > c.first; });
        for (const auto& item : ordered) {
            Board child = b;
            child.makeMove(item.second);
            const int score = -quiescence(child,-beta,-alpha,ply+1);
            if (stop.load()) return alpha;
            if (score >= beta) return beta;
            if (score > alpha) alpha = score;
        }
        return alpha;
    }

    int negamax(Board& b, int depth, int alpha, int beta, int ply, bool allowNull = true) {
        if (timeUp()) return evaluate(b);
        ++nodes;
        if (ply >= MAX_PLY-1) return evaluate(b);
        if (b.halfmove >= 100 || b.isRepetition() || b.isInsufficientMaterial()) return 0;
        const bool check = b.inCheck(b.side);
        if (check && depth > 0) ++depth;
        if (depth <= 0) return quiescence(b,alpha,beta,ply);

        const int originalAlpha = alpha;
        Move ttMove{};
        const auto it = table.find(b.hash);
        if (it != table.end()) {
            ttMove = it->second.best;
            if (it->second.depth >= depth) {
                const int ttScore = scoreFromTT(it->second.score,ply);
                if (it->second.bound == 0) return ttScore;
                if (it->second.bound == 1 && ttScore >= beta) return ttScore;
                if (it->second.bound == 2 && ttScore <= alpha) return ttScore;
            }
        }

        if (allowNull && depth >= 3 && !check && ply > 0) {
            bool hasNonPawn = false;
            for (char p : b.squares) {
                if (p != '.' && pieceSide(p) == b.side &&
                    std::string_view("NBRQnbrq").find(p) != std::string_view::npos) {
                    hasNonPawn = true;
                    break;
                }
            }
            if (hasNonPawn) {
                Board nullBoard = b;
                nullBoard.makeNullMove();
                const int reduction = 2 + depth/4;
                const int nullScore = -negamax(nullBoard,depth-1-reduction,-beta,-beta+1,ply+1,false);
                if (stop.load()) return alpha;
                if (nullScore >= beta) return beta;
            }
        }

        auto moves = b.legalMoves();
        if (moves.empty()) return check ? -MATE + ply : 0;
        std::stable_sort(moves.begin(),moves.end(),
            [&](const Move& a,const Move& c) {
                return moveOrderScore(b,a,ttMove,ply) > moveOrderScore(b,c,ttMove,ply);
            });

        Move bestMove = moves.front();
        int bestScore = -INF;
        int moveNumber = 0;
        for (const Move& m : moves) {
            Board child = b;
            child.makeMove(m);
            const bool quiet = !m.promotion &&
                b.squares[static_cast<std::size_t>(m.to)] == '.' &&
                !(m.flags & EN_PASSANT);
            const bool givesCheck = child.inCheck(child.side);
            int reduction = 0;
            if (depth >= 3 && moveNumber >= 4 && quiet && !check && !givesCheck)
                reduction = 1 + (moveNumber >= 10 && depth >= 5 ? 1 : 0);

            int score;
            if (moveNumber == 0) score = -negamax(child,depth-1,-beta,-alpha,ply+1);
            else {
                score = -negamax(child,depth-1-reduction,-alpha-1,-alpha,ply+1);
                if (!stop.load() && score > alpha)
                    score = -negamax(child,depth-1,-alpha-1,-alpha,ply+1);
                if (!stop.load() && score > alpha && score < beta)
                    score = -negamax(child,depth-1,-beta,-alpha,ply+1);
            }
            if (stop.load()) return alpha;
            ++moveNumber;
            if (score > bestScore) { bestScore = score; bestMove = m; }
            if (score > alpha) {
                alpha = score;
                if (ply < MAX_PLY) {
                    pvTable[static_cast<std::size_t>(ply)][static_cast<std::size_t>(ply)] = m;
                    const int childLen = pvLength[static_cast<std::size_t>(ply+1)];
                    for (int j = ply+1; j < childLen && j < MAX_PLY; ++j)
                        pvTable[static_cast<std::size_t>(ply)][static_cast<std::size_t>(j)] =
                            pvTable[static_cast<std::size_t>(ply+1)][static_cast<std::size_t>(j)];
                    pvLength[static_cast<std::size_t>(ply)] = std::max(ply+1,childLen);
                }
                if (quiet && ply < MAX_PLY) {
                    killers[static_cast<std::size_t>(ply)][1] = killers[static_cast<std::size_t>(ply)][0];
                    killers[static_cast<std::size_t>(ply)][0] = m;
                    int& h = historyHeuristic[b.side == WHITE ? 0 : 1][m.from][m.to];
                    h = std::min(500000,h + depth*depth);
                }
            }
            if (alpha >= beta) break;
        }

        TTEntry entry;
        entry.key = b.hash;
        entry.best = bestMove;
        entry.score = scoreToTT(bestScore,ply);
        entry.depth = depth;
        entry.bound = bestScore <= originalAlpha ? 2 : bestScore >= beta ? 1 : 0;
        if (table.size() > 650000) table.clear();
        table[b.hash] = entry;
        return bestScore;
    }

    int searchRoot(Board& root, const std::vector<Move>& rootMoves, int depth, int alpha, int beta) {
        int bestScore = -INF;
        std::vector<Move> moves = rootMoves;
        const auto it = table.find(root.hash);
        const Move ttMove = it == table.end() ? Move{} : it->second.best;
        std::stable_sort(moves.begin(),moves.end(),
            [&](const Move& a,const Move& c) {
                return moveOrderScore(root,a,ttMove,0) > moveOrderScore(root,c,ttMove,0);
            });
        Move best{};
        int moveNumber = 0;
        pvLength.fill(0);
        for (const Move& m : moves) {
            Board child = root;
            child.makeMove(m);
            int score;
            if (moveNumber == 0) score = -negamax(child,depth-1,-beta,-alpha,1);
            else {
                score = -negamax(child,depth-1,-alpha-1,-alpha,1);
                if (!stop.load() && score > alpha)
                    score = -negamax(child,depth-1,-beta,-alpha,1);
            }
            if (stop.load()) break;
            ++moveNumber;
            if (score > bestScore) { bestScore = score; best = m; }
            if (score > alpha) alpha = score;
            if (alpha >= beta) break;
        }
        if (best.from >= 0) {
            if (table.size() > 650000) table.clear();
            table[root.hash] = TTEntry{root.hash,best,scoreToTT(bestScore,0),depth,0};
            currentPv.clear();
            Board pvBoard = root;
            for (int ply = 0; ply < depth && ply < MAX_PLY; ++ply) {
                const auto pvIt = table.find(pvBoard.hash);
                if (pvIt == table.end()) break;
                const auto legal = pvBoard.legalMoves();
                const auto found = std::find(legal.begin(),legal.end(),pvIt->second.best);
                if (found == legal.end()) break;
                currentPv.push_back(*found);
                pvBoard.makeMove(*found);
            }
        }
        return bestScore;
    }
};

std::string scoreText(int score) {
    std::ostringstream out;
    if (std::abs(score) > MATE-MAX_PLY) {
        const int moves = (MATE-std::abs(score)+1)/2;
        out << "mate " << (score < 0 ? -moves : moves);
    } else out << "cp " << score;
    return out.str();
}

std::mutex outputMutex;

void uciInfo(const SearchInfo& info) {
    std::ostringstream out;
    out << "info depth " << info.depth << " score " << scoreText(info.score)
        << " nodes " << info.nodes << " time " << info.timeMs;
    const auto nps = info.timeMs > 0 ?
        info.nodes * 1000U / static_cast<std::uint64_t>(info.timeMs) : info.nodes;
    out << " nps " << nps << " pv";
    for (const Move& m : info.pv) out << ' ' << moveToUci(m);
    std::lock_guard<std::mutex> lock(outputMutex);
    std::cout << out.str() << std::endl;
}

void runUci() {
    Board board;
    std::atomic_bool stopFlag{false};
    std::thread worker;
    int hashMb = 32;
    auto stopWorker = [&]() {
        stopFlag.store(true);
        if (worker.joinable()) worker.join();
    };

    std::string line;
    while (std::getline(std::cin,line)) {
        std::istringstream in(line);
        std::string command;
        in >> command;
        if (command.empty()) continue;

        if (command == "uci") {
            std::cout << "id name Deepfish 0.1" << std::endl;
            std::cout << "id author Raven Software" << std::endl;
            std::cout << "option name Hash type spin default 32 min 1 max 512" << std::endl;
            std::cout << "uciok" << std::endl;
        } else if (command == "isready") {
            std::cout << "readyok" << std::endl;
        } else if (command == "setoption") {
            std::string name, option, value;
            in >> name >> option >> value;
            if (name == "name" && option == "Hash" && value == "value") {
                int mb = hashMb;
                if (in >> mb) hashMb = std::clamp(mb,1,512);
            }
        } else if (command == "ucinewgame") {
            stopWorker();
            board.setFen(std::string(START_FEN));
        } else if (command == "position") {
            stopWorker();
            std::string type;
            in >> type;
            Board next;
            bool valid = true;
            if (type == "startpos") next.setFen(std::string(START_FEN));
            else if (type == "fen") {
                std::string fen, token;
                for (int i = 0; i < 6 && (in >> token); ++i) {
                    if (!fen.empty()) fen += ' ';
                    fen += token;
                }
                valid = next.setFen(fen);
            } else valid = false;

            std::string token;
            while (valid && in >> token) {
                if (token == "moves") continue;
                const auto move = parseUciMove(next,token);
                if (!move) { valid = false; break; }
                next.makeMove(*move);
            }
            if (valid) board = std::move(next);
            else std::cerr << "info string rejected invalid position command" << std::endl;
        } else if (command == "go") {
            stopWorker();
            stopFlag.store(false);
            SearchLimits limits;
            std::string token;
            bool doPerft = false;
            int requestedPerftDepth = 1;
            while (in >> token) {
                if (token == "depth") in >> limits.depth;
                else if (token == "nodes") in >> limits.nodes;
                else if (token == "movetime") in >> limits.moveTimeMs;
                else if (token == "wtime") in >> limits.whiteTimeMs;
                else if (token == "btime") in >> limits.blackTimeMs;
                else if (token == "winc") in >> limits.whiteIncMs;
                else if (token == "binc") in >> limits.blackIncMs;
                else if (token == "movestogo") in >> limits.movesToGo;
                else if (token == "infinite") limits.infinite = true;
                else if (token == "perft") {
                    in >> requestedPerftDepth;
                    doPerft = true;
                    break;
                }
            }
            if (doPerft) {
                const auto perftStart = std::chrono::steady_clock::now();
                const auto nodes = perft(board,requestedPerftDepth);
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now()-perftStart).count();
                std::cout << "info string perft " << requestedPerftDepth
                          << " nodes " << nodes << " time " << ms << std::endl;
                std::cout << "bestmove 0000" << std::endl;
                continue;
            }
            if (limits.whiteTimeMs || limits.blackTimeMs) {
                const int remaining = board.side == WHITE ? limits.whiteTimeMs : limits.blackTimeMs;
                const int increment = board.side == WHITE ? limits.whiteIncMs : limits.blackIncMs;
                const int divisor = limits.movesToGo > 0 ? limits.movesToGo : 28;
                if (limits.moveTimeMs == 0)
                    limits.moveTimeMs = std::max(20,remaining/divisor + increment*3/4);
            }
            if (limits.depth < 1) limits.depth = 1;
            Board searchBoard = board;
            worker = std::thread([searchBoard=std::move(searchBoard),limits,&stopFlag,hashMb]() mutable {
                Search search(stopFlag,limits,hashMb,uciInfo);
                const SearchResult result = search.run(std::move(searchBoard));
                std::lock_guard<std::mutex> lock(outputMutex);
                std::cout << "bestmove " << (result.hasBest ? moveToUci(result.best) : "0000") << std::endl;
            });
        } else if (command == "stop") {
            stopWorker();
        } else if (command == "quit") {
            stopWorker();
            break;
        }
    }
    stopWorker();
}

bool selfTest() {
    struct Test {
        const char* name;
        const char* fen;
        std::array<std::uint64_t,4> expected;
        int depths;
    };
    const std::array<Test,4> tests = {{
        {"start position",START_FEN.data(),{20,400,8902,197281},4},
        {"Kiwipete","r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",{48,2039,97862,4085603},4},
        {"endgame and en-passant","8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",{14,191,2812,43238},4},
        {"castling and promotions","r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",{6,264,9467,422333},4}
    }};
    bool ok = true;
    for (const auto& test : tests) {
        Board b;
        if (!b.setFen(test.fen)) {
            std::cerr << "FAIL " << test.name << ": invalid FEN\n";
            return false;
        }
        for (int d = 1; d <= test.depths; ++d) {
            Board copy = b;
            const auto got = perft(copy,d);
            const auto expected = test.expected[static_cast<std::size_t>(d-1)];
            const bool pass = got == expected;
            std::cout << (pass ? "PASS " : "FAIL ") << test.name << " depth " << d
                      << ": " << got << " (expected " << expected << ")\n";
            ok = ok && pass;
            if (!pass) break;
        }
    }
    return ok;
}

} // namespace deepfish

int main(int argc, char** argv) {
    using namespace deepfish;
    if (argc > 1 && std::string_view(argv[1]) == "--selftest")
        return selfTest() ? 0 : 1;
    if (argc > 1 && std::string_view(argv[1]) == "--perft") {
        const int depth = argc > 2 ? std::max(0,std::atoi(argv[2])) : 4;
        Board b;
        std::cout << perft(b,depth) << '\n';
        return 0;
    }
    runUci();
    return 0;
}
