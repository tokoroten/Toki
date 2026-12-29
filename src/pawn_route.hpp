#pragma once

#include "engine.hpp"
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace tsume {

// 打歩詰の打開: the shortest way to a mate which only the ban on mate by a
// pawn drop prevents. At a position of the solution, look for a check which
// would mate within the length of the solution, and sooner than it really
// does, if such a mate were legal (switches.pawn_mate).
class PawnRoute {
public:
    using Engine = Solver::Impl;
    struct Node {                  // an attacking position of the solution
        Board board;
        int ply, plies;            // of its first move, from 1, and to the mate
        std::vector<Move> correct;
    };
    // The engine 'free' is started for the same diagram, under the switch. It
    // must have tables of its own, since both rules use the same keys. Every
    // question may take 'nodes' nodes, 0 for no limit.
    PawnRoute(Engine& real, Engine& free, std::uint64_t nodes) : real(real), free(free), nodes(nodes) {}
    // The nodes in order of ply. Among equally short ways the first node
    // counts, then the order of the moves in USI notation.
    void find(std::span<const Node>, int plies);

    static inline std::size_t widest = 2000; // positions to look at for the line

    int length = 0;                // plies from the root to that mate. 0: none
    int node = 0;                  // where it leaves the solution
    Move move{};                   // the check there
    bool direct = false;           // a correct move which would mate sooner, or the pawn drop itself
    std::vector<Move> line;        // from that check on. It ends in the pawn drop if any does,
    std::string ending;            // unless the search for such a line stopped for this reason
    bool complete = false;         // no question was left open that could give a shorter way

private:
    template<class Search> bool ask(Engine&, bool pawn_mate, Search&&);
    bool best_line(Board, Side, int plies, std::vector<Move>&, bool drop);
    Engine &real, &free;
    const std::uint64_t nodes;
    std::set<std::pair<Key,Hand>> seen;
    bool surplus = false;
    std::string why;               // of the last ask() that failed
};
}  // namespace tsume
