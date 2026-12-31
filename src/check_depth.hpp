#pragma once

#include "board.hpp"
#include <optional>
#include <unordered_map>
#include <vector>

namespace tsume {

// For how many checks in a row can the attacker go on, if the defender wants
// to stop them as soon as possible? Every legal check and every legal evasion
// counts, futile interpositions included, and a mate is worth any number.
// The move which reaches a position already on the board on this path, the
// first one included, ends the run and does not count.
//
// This uses move generation alone, neither the solver nor its tables.
class CheckDepth {
public:
    struct Result {
        int checks = 0;          // the most checks proved, up to the cap
        bool exact = false;      // one more is refuted
        bool capped = false;     // reached the cap
        bool stopped = false;    // out of nodes
        std::optional<bool> mate; // is there a mate within the cap? Nothing if undecided
        std::uint64_t nodes = 0;
    };
    // The attacker is to move. Every call starts a path of its own and may
    // enter 'nodes' positions, 0 for no limit. What is refuted on any path
    // is kept for the next calls.
    Result solve(const Board&, int cap, std::uint64_t nodes);
    std::size_t table_size() const { return table.size(); }
    // The table stops growing here, about 250 MB. This only costs time.
    static constexpr std::size_t MaxTable = 1<<22;

private:
    struct Place {
        Key key;
        Hand hand;
        bool operator==(const Place&) const = default;
    };
    struct Hash { std::size_t operator()(const Place& p) const { return p.key ^ (Key(p.hand)*0x9e3779b97f4a7c15ull); } };
    struct Entry { std::uint8_t refuted = 255, no_mate = 0; std::uint16_t best = 0; };
    // The answer, and for a refutation the highest place on the path (0 is
    // the root) whose repetition it used.
    struct Answer { bool yes; int from; };
    static constexpr int Free = 1<<20;
    Entry* entry(const Place&);
    static Place place(const Board& b, Side turn);
    template<bool Mate> Answer attack(Board&, int checks);
    template<bool Mate> Answer defend(Board&, int checks);
    int on_path(const Place&) const;
    void enter();

    std::unordered_map<Place,Entry,Hash> table;
    std::vector<Place> path;
    std::uint64_t used = 0, limit = 0;
};
}  // namespace tsume
