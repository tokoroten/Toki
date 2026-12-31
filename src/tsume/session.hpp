#pragma once

#include "../solver.hpp"
#include "tree.hpp"
#include <array>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tsume {

// Which replies count towards the length of a mate. It never changes
// whether a position is mate.
// Tsume is TSUME's rule F: a captured block goes back and nearer effective
// blocks count, as in Toki's own rule. See RuleSwitches for what differs.
enum class RuleF { None, Tsume };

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
#ifdef __EMSCRIPTEN__
    static constexpr std::size_t Widest = 200'000; // positions. The memory is small there
#else
    static constexpr std::size_t Widest = 1'000'000;
#endif
    struct Edge { Move move; int to; };
    struct Node {
        Board board;
        Side turn;
        int plies;                // to the mate
        int value;                // the same as the engine counts it, a surplus included
        bool amari = false;       // the attacker can keep a piece at no loss of time
        bool clean = false;       // rule C holds from here on
        bool main = false;        // in the main-line region R
        std::vector<Edge> edges;  // correct checks, or longest replies
        std::vector<Move> futile; // futile interpositions, with Ask::replies
    };
    // All of it together, the text of the answer included, by a count of what
    // it holds and not by asking the system: the same answer everywhere.
    static constexpr std::size_t MaxBytes = std::size_t(512)<<20;
    static inline std::size_t widest = Widest, largest = MaxBytes; // tests make them smaller
    bool known = false;
    std::vector<Node> nodes;      // the root is the first
    std::vector<Move> line;
    std::string reason;           // why not known

    // An equally long defence that leaves the attacker a piece is only a
    // variation, unless every one of them does.
    bool candidate(const Node& n, const Edge& x) const { return n.turn==Attack || n.amari || !nodes[x.to].amari; }
};

// The checks of the main region which mate although they are not correct:
// other mates than the main line's, however long.
struct Yozume {
    struct Mate { Move move; std::vector<Move> pv; }; // pv: from the check on, of any length. Empty if not known
    struct Node {
        int region;                  // index of the position there
        int checks = 0;
        std::vector<Mate> mates;
        std::vector<Move> unknown;   // out of nodes
        std::vector<Move> pawn;      // illegal, a mate by a pawn drop
    };
    bool asked = false, visited = false; // every check was asked about,
    bool complete = false;               // and every one is decided
    std::vector<Node> nodes;         // attack nodes with three plies or more
    std::uint64_t searched = 0;
    std::string reason;              // why not asked
};

// Is there any other mate at all (rule B)? Moves which a rule excuses are not
// one: a merging promotion, and at a mate in one the same man.
struct AnyYozume {
    enum State { No, Yes, Open } state = Open;
    struct Item { int region; std::vector<Move> moves; bool longer; }; // position and checks
    bool asked = false;
    Item witness{};                  // for Yes
    std::vector<Item> drops;         // for Open: one distant drop on several squares. Do they all merge?
    std::vector<Item> unknown;       // for Open: out of nodes
    std::uint64_t searched = 0;
    int questions = 0;
    std::string reason;              // why not asked
};

// Board men which take no part in the solution, see ../idle.hpp.
struct Idle {
    bool asked = false, visited = false; // every man was looked at,
    bool complete = false;               // and every one is decided
    Bits men = 0, open = 0;          // proved idle, not decided
    std::uint64_t searched = 0;
    std::string reason;              // why some are open, or not asked
};

// The shortest way to a mate that only the ban on mate by a pawn drop
// prevents, from a position of the main region. See ../pawn_route.hpp.
struct Route {
    bool asked = false, complete = false;
    int length = 0, ply = 0;         // from the root to the mate, and where it leaves the solution. 0: none
    int region = 0;                  // index of that position
    Move move{}, main{};             // its first move there, and the correct one
    bool direct = false;             // a correct move which would mate sooner, or the drop itself
    bool on_line = false;
    std::vector<Move> path, line;    // up to there, and from there to the mate (empty: could not be restored)
    std::uint64_t searched = 0;
    std::string reason;              // why not asked
    std::string ending;              // why a line which ends in the pawn drop may have been missed
};

// How each wrong check of the stored tree fails when no limit is set to the
// length. The tree itself only says that there is no mate within the plies
// still allowed, so that its reply may lose later.
struct Escapes {
    static constexpr std::uint64_t MaxNodes = 1'000'000; // of each question, if Ask::nodes allows more
    static constexpr std::uint64_t MaxTotal = 20'000'000; // of all of them. The reason for what is then left open is "total"
    static inline std::uint64_t most = MaxTotal;         // tests make it smaller
    enum State {
        Open,   // not decided
        Escape, // after the reply there is no mate at any length
        Mate    // every reply loses. This one holds out longest
    };
    struct Answer {
        State state = Open;
        Move reply{};
        int checks = 0;        // Escape: the attacker's legal checks after it
        int plies = 0;         // Mate: to the mate, the check included. 0: not known, then the
        int over = 0;          //       tree's reply, and a mate takes more plies than this
        std::string reason;    // Open, or the length of a Mate: why
    };
    bool asked = false, visited = false; // every wrong check was looked at
    bool failed = false;                 // not even the memory for a list of them
    std::map<std::pair<int,int>,Answer> answers; // by node and edge of the tree
    std::uint64_t searched = 0;
    int questions = 0, positions = 0;
    std::string reason;                  // why not visited
};

struct Ask {
    RuleF rule = RuleF::None;
    bool pawn_mate = false;  // mate by a pawn drop is legal
    bool region = false;     // needs shortest, and the attacker to move
    bool tree = false;       // needs shortest, and the attacker to move
    bool yozume = false, idle = false; // these need region
    bool any_yozume = false; // likewise
    bool only_verdict = false; // no line
    int idle_cap = 45;       // plies from the root for a mate that an idle man could prevent
    bool route = false;      // also needs region
    bool first_flaw = false; // stop at the first flaw that is certain
    bool escapes = false;    // needs tree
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
    Escapes escapes;
    Yozume yozume;
    AnyYozume any;
    Idle idle;
    Route route;
    int value = 0;           // of the shortest mate as the engine counts it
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
    static bool has_flaw(const Reply&);          // a certain one is known already
    static std::string first_flaw(const Reply&); // after any_yozume and idle with first_flaw
private:
    bool prepare(const Board&, const Ask&); // true if the tables were kept
    void prove(Board, Side, const Ask&, Reply&);
    void line(const Board&, Side, const Ask&, Reply&);
    void sort_replies(const Board&, Reply&);
    void walk_region(const Board&, const Ask&, Reply&);
    void find_yozume(const Ask&, Reply&);
    void list_yozume(const Ask&, Reply&);
    void find_route(const Ask&, Reply&);
    void find_idle(const Board&, const Ask&, Reply&);
    void find_escapes(const Ask&, Reply&);
    Reply mate_after(const Board&, std::uint64_t nodes, bool fresh, bool line = true, Side turn = Defend);
    std::vector<Move> within(Board, Side, int limit);
    bool replay(Board, Side, const std::vector<Move>&, RuleF);

    int hash;
    std::unique_ptr<Solver::Impl> engine;
    RuleF last = RuleF::None;
    bool last_pawn_mate = false;
    std::array<int,King> last_men{};
    bool side_used = false;        // in this question, by mate_after
    std::unique_ptr<Session> side; // for questions about mate alone, off the solution
    struct Proof;
    std::unique_ptr<Proof> proof;
};
}  // namespace tsume
