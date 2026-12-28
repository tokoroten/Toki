#pragma once

#include "../solver.hpp"
#include <memory>
#include <string>
#include <vector>

namespace tsume {

// Which replies count towards the length of a mate. It never changes
// whether a position is mate.
enum class RuleF { None, Toki };

struct Ask {
    RuleF rule = RuleF::None;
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
    std::vector<Move> within(Board, Side, int limit);
    bool replay(Board, Side, const std::vector<Move>&, RuleF);

    int hash;
    std::unique_ptr<Solver::Impl> engine;
    RuleF last = RuleF::None;
    struct Proof;
    std::unique_ptr<Proof> proof;
};
}  // namespace tsume
