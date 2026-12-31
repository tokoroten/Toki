#pragma once

#include "../solver.hpp"
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace tsume {

// The solution tree TSUME stores for a work. Unlike Region it holds every
// legal check and every legal reply: each reply that is not futile is
// answered down to the mate, and each check that is not correct carries the
// one reply the game plays against it.
//
// A node is a position together with the plies still allowed there (the
// length of the root minus its depth), so ids and transpositions follow from
// the order of construction alone: depth first, moves in USI order.
struct Tree {
    struct Edge {
        Move move;
        bool mate = true;      // false: no mate within the plies still allowed
        bool useless = false;  // a futile interposition
        int plies = -1;        // to the mate, this move included
        int next = -1;         // correct checks and replies that are not futile
        Move reply{};          // against a check that is not correct
    };
    struct Node {
        Board board;
        Side turn;
        int plies;             // to the mate
        bool amari = false, clean = false;
        std::vector<Edge> edges;
        int left = 0;          // plies still allowed
        bool main = false;     // in the main region
        bool longest(const Edge& e) const { return !e.useless && e.mate && e.plies==plies; }
        bool mated() const;    // nothing but futile replies
    };
    bool known = false;
    std::string reason;        // why not known
    std::vector<Node> nodes;   // the root is the first
    std::vector<Move> line;    // the main line read from the tree
    std::uint64_t searched = 0, shared = 0; // engine nodes, transpositions
    int branching = 0, widest = 0; // attack nodes of the main region with several correct checks, the most of them
    bool covered = false;      // every legal reply is listed, by a generator of its own

    // In the main region: correct checks, or longest replies except those
    // that let the attacker keep a piece where another longest reply does not.
    bool candidate(const Node&, const Edge&) const;
    // In the tree as it is written: not futile, nor a longest reply outside the main region.
    bool stored(const Node&, const Edge&) const;
    std::vector<int> stored_nodes() const; // reached by such edges, in the order they are written
};

std::vector<Move> in_usi_order(const Board&, Side turn);

std::pair<std::string,bool> line_key(Move); // USI order, a promotion before the same move without it

class TreeBuilder {
public:
    using Engine = Solver::Impl;
    static constexpr std::size_t MaxNodes = 200'000;
    TreeBuilder(Engine& engine, Tree& tree) : e(engine), tree(tree) {}
    // The root is an attack position whose shortest mate takes plies.
    // Throws search::Stop when a resource runs out or an answer contradicts another.
    void build(const Board& root, int plies);
    // A mate which takes more than over plies, the defender to move: its
    // shortest length and the reply that holds out for it. When this is
    // stopped, over is the most plies known not to be enough.
    void measure(const Board&, int& over, int& plies, Move& reply);
private:
    bool within(const Board&, Side, int plies);
    int exact(const Board&, Side, int low, int high);
    bool futile(const Board&, Move, int plies);
    int attack(const Board&, int left, int plies);
    int defence(const Board&, int left, int plies);
    int enter(const Board&, Side, int left, int plies, bool& fresh);
    Tree::Edge check(const Board&, Move, int left, int plies);
    Move escape(const Board&, int left);
    Move resistance(const Board&, int plies);
    void read();
    bool all_replies(const Tree::Node&) const;

    Solver::Impl& e;
    Tree& tree;
    std::map<std::tuple<std::uint64_t,std::uint64_t,Hand,int>,int> known;
};
}  // namespace tsume
