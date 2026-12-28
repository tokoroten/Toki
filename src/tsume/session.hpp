#pragma once

#include "../solver.hpp"
#include "tree.hpp"
#include <memory>
#include <string>
#include <vector>

namespace tsume {

// Which replies count towards the length of a mate. It never changes
// whether a position is mate.
// Tsume is TSUME's rule F: a captured block goes back and nearer effective
// blocks count, as in Toki's rule, but a surplus never decides between equal
// lengths and a board piece that interposes is always a reply.
enum class RuleF { None, Toki, Tsume };

// How the replies to a check count, at its shortest length.
struct Replies {
    bool known = false;
    std::vector<Move> futile;   // futile interpositions
    std::vector<Move> longest;  // the others after which the mate takes longest
    std::string reason;         // why not known
};

// Every position reached from the root by correct checks (those attaining the
// shortest mate) and longest effective replies, and the line TSUME displays.
struct Region {
    struct Edge { Move move; int to; };
    struct Node {
        Board board;
        Side turn;
        int plies;                // to the mate
        bool amari = false;       // the attacker can keep a piece at no loss of time
        bool clean = false;       // rule C holds from here on
        bool main = false;        // in the main-line region R
        std::vector<Edge> edges;  // correct checks, or longest replies
        std::vector<Move> futile; // futile interpositions, with Ask::replies
    };
    bool known = false;
    std::vector<Node> nodes;      // the root is the first
    std::vector<Move> line;
    std::string reason;           // why not known
};

struct Ask {
    RuleF rule = RuleF::None;
    RuleSwitches switches;   // ignored under None
    bool region = false;     // needs shortest, and the attacker to move
    std::size_t region_max = 200'000; // positions
    bool tree = false;       // needs shortest, and the attacker to move
    bool replies = false;    // sort the replies at a defence root (needs shortest)
    std::uint64_t nodes = 0; // of the mate search, and again of the line. 0 is unlimited
    int maxlen = -1;         // mate within this many plies? -1: at any length
    bool shortest = false;   // post=MinLength
    bool keep = false;       // reuse the tables of the previous question
};

struct Reply {
    enum Verdict { Mate, NoMate, NotWithin, Unknown, Error } verdict = Unknown;
    std::string reason;      // why it is unknown or an error
    std::vector<Move> pv;    // only with complete
    bool complete = false;   // pv was replayed to a mate
    bool minimal = false;    // no shorter mate exists under the rule
    Replies replies;
    Region region;
    Tree tree;
    std::string line_reason; // why a proved mate has no line or no shortest length
    std::uint64_t nodes = 0;
    bool kept = false;       // the tables were in fact reused
};

// One thread asking one question at a time. Attack is always the side
// giving mate. Positions are taken without history, as KomoringHeights
// does: a mate may pass through a position seen before the root.
class Session {
public:
    explicit Session(int hash_mib);
    ~Session();
    Reply ask(const Board&, Side turn, const Ask&);
private:
    bool prepare(const Board&, const Ask&); // true if the tables were kept
    void prove(Board, Side, const Ask&, Reply&);
    void line(const Board&, Side, const Ask&, Reply&);
    void sort_replies(const Board&, Reply&);
    void walk_region(const Board&, const Ask&, Reply&);
    std::vector<Move> within(Board, Side, int limit);
    bool replay(Board, Side, const std::vector<Move>&, RuleF);

    int hash;
    std::unique_ptr<Solver::Impl> engine;
    RuleF last = RuleF::None;
    struct Proof;
    std::unique_ptr<Proof> proof;
};
}  // namespace tsume
