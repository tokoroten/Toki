#pragma once

#include "engine.hpp"
#include <functional>
#include <optional>
#include <vector>

namespace tsume {

// Which men of a composition take no part in it.
//
// A man (never a king) takes part if, in the solution,
//  (a) it moves, captures or is captured,
//  (b) it guards the king's square or one next to it, or belongs to the
//      defender and stands next to the king,
//  (c) it is all that keeps an attacking line piece from such a square,
//  (d) some reply by which a wrong check fails moves it, if it is the
//      defender's, or captures it, if it is the attacker's, or
//  (e) taking it off the board would allow a check that is illegal now and
//      gives another mate.
// The solution is every check that mates within the length left and every
// reply except futile interpositions, whatever its length. Longer replies
// that a rule permits as mere variations are not part of it.
class IdlePieces {
public:
    // The marks alone, without any search. A man which has not moved by (a)
    // still stands where it began. Hence it is enough to keep the squares of
    // the men which are idle so far.
    explicit IdlePieces(const Board& root) : left(root.occupied) {
        // Not pieces[side][King]: horses and dragons are in that group, too.
        for (int king : root.king) if (king!=None) left &= ~bit(king);
    }
    Bits idle() const { return left; }
    void see(const Board&);              // a position of the solution: (b) and (c)
    void play(Move m) { use(moved(m)); } // a move of the solution: (a)
    void use(Bits men) { left &= ~men; }
    // The idle men which this reply to a wrong check moves or captures: (d).
    // They take part if the check fails against the reply.
    Bits needed(Move check, Move reply) const;
    // The checks which only the man on this square forbids in b. Without him
    // the attacker plays one of them on 'without', where he is in the
    // defender's hand. He takes part if one of them mates: (e).
    static std::vector<Move> prevented(const Board& b, int square, Board& without);

private:
    static Bits moved(Move m) { return bit(m.to()) | (m.is_drop() ? Bits(0) : bit(m.from())); }
    Bits left;
};

// Finds them under the current rules of the engine, for a diagram which is
// known to mate in 'plies'. The engine may stop anywhere. The men which are
// still idle at that point are undecided.
class IdleSearch {
public:
    using Engine = Solver::Impl;
    static constexpr std::size_t MaxNodes = 200'000; // positions of the solution
    struct Check { Board board; int plies; std::vector<Move> correct; }; // an attack node

    IdleSearch(Engine& engine, const Board& root, int plies) : men(root), e(engine), root(root), plies(plies) {}
    void wrong_checks(const Check&);     // (d) at one node
    bool solution();                     // (a) to (d). False: too many positions
    // (e), after solution(). The callback says whether the position after a
    // check mates, given the plies played before it, or nothing if it cannot.
    using Mates = std::function<std::optional<bool>(const Board&, int before)>;
    std::optional<bool> prevents(int square, const Mates&) const;
    bool within(const Board&, Side, int plies) const;

    IdlePieces men;
private:
    Engine& e;
    const Board root;
    const int plies;
    std::vector<Check> checks;
};
}  // namespace tsume
