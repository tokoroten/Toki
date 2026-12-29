#include "idle.hpp"
#include <algorithm>
#include <set>
#include <tuple>

namespace tsume {
using namespace search;

void IdlePieces::see(const Board& b) {
    if (!left) return;
    const int k = b.king[Defend];
    const Bits zone = table::step[piece(Defend,King)][k] | bit(k);
    left &= ~(b.side[Defend] & zone);
    for (Bits z = zone; z && left;) {
        const int to = pop(z);
        left &= ~(b.attackers(to,Attack) | b.attackers(to,Defend));
    }
    for (Bits men = b.side[Attack]; men && left;) {
        const int from = pop(men);
        for (Bits to = table::range[b.cell[from]][from] & zone; to;) {
            const Bits blockers = table::between[from][pop(to)] & b.occupied;
            if (blockers && !many(blockers)) left &= ~blockers;
        }
    }
}

Bits IdlePieces::needed(Move check, Move reply) const {
    if (reply.is_drop()) return 0;
    Bits men = bit(reply.from());
    if (reply.capture) {
        // The man taken may be the one which has just given check.
        if (reply.to()!=check.to()) men |= bit(reply.to());
        else if (!check.is_drop()) men |= bit(check.from());
    }
    return men & left;
}

std::vector<Move> IdlePieces::prevented(const Board& b, int square, Board& without) {
    const bool own = (b.side[Attack] & bit(square)) != 0;
    const int man = b.at(square), kind = man>King ? raw(man) : man;
    // Take back the drop which would have put him there.
    without = b;
    without.undo(own ? Attack : Defend,Move(80+kind,square,kind,0,man>King));
    ++without.search_ply;
    if (own) without.give_back(kind);
    std::vector<Move> found;
    if (without.checkers(Defend)) return found;
    MoveList with, now;
    b.generate(Attack,with);
    without.generate(Attack,now);
    for (Move m : now) {
        if (with.find(m.code)) continue;
        bool illegal;
        if (m.to()==square) illegal = m.is_drop() || own;
        else if (m.is_drop()) illegal = m.before==Pawn; // two on a file, or mate by the drop
        else illegal = (table::between[m.from()][m.to()] & bit(square)) != 0;
        if (!illegal && b.king[Attack]!=None) {
            Board after = b;
            after.play(Attack,m);
            illegal = after.checkers(Attack) != 0;
        }
        // Else it is legal already, and only becomes a check without him.
        if (illegal) found.push_back(m);
    }
    return found;
}

bool IdleSearch::within(const Board& b, Side turn, int plies) const {
    if (plies<(turn==Attack)) return false;
    Board copy = b;
    return e.can(copy,turn,score(plies),0);
}

void IdleSearch::wrong_checks(const Check& at) {
    MoveList moves, replies;
    at.board.generate(Attack,moves);
    for (Move m : moves) {
        if (!men.idle()) return;
        if (std::find(at.correct.begin(),at.correct.end(),m)!=at.correct.end()) continue;
        Board b = at.board;
        b.play(Attack,m);
        b.generate(Defend,replies);
        for (Move r : replies) {
            const Bits needed = men.needed(m,r);
            if (!needed) continue;
            Board after = b;
            after.play(Defend,r);
            if (!within(after,Attack,at.plies-2)) men.use(needed);
        }
    }
}

bool IdleSearch::solution() {
    // The same position can be left with a different number of plies.
    std::vector<std::tuple<Board,Side,int>> todo{{root,Attack,plies}};
    std::set<std::tuple<Key,Key,Hand,int>> seen;
    while (!todo.empty() && men.idle()) {
        const auto [b,turn,left] = todo.back();
        todo.pop_back();
        if (!seen.insert({position_key(b.key,turn),second_key(b),b.hand[Attack],left}).second) continue;
        if (seen.size()>MaxNodes) return false;
        men.see(b);
        MoveList moves;
        b.generate(turn,moves);
        Check at{b,left,{}};
        for (Move m : moves) {
            Board child = b;
            child.play(turn,m);
            int next = left-1;
            if (turn==Attack) {
                if (!within(child,Defend,next)) continue;
                at.correct.push_back(m);
            } else {
                if (e.useless(b,m,score(left))) continue;
                if (!within(child,Attack,next)) {
                    if (e.rules!=Rules::Tsume) continue;
                    throw Stop{"reply outlasts its node"};
                }
                // The shortest mate after this reply, mostly the longest.
                int low = 1;
                if (next>=5 && !within(child,Attack,next-2)) low = next;
                while (low<next) {
                    const int mid = low+(next-low)/4*2;
                    if (within(child,Attack,mid)) next = mid;
                    else low = mid+2;
                }
            }
            men.play(m);
            todo.emplace_back(child,other(turn),next);
        }
        if (turn==Attack) checks.push_back(std::move(at));
    }
    for (const auto& at : checks) wrong_checks(at);
    return true;
}

std::optional<bool> IdleSearch::prevents(int square, const Mates& mates) const {
    bool open = false;
    for (const auto& at : checks) {
        Board without;
        for (Move m : IdlePieces::prevented(at.board,square,without)) {
            without.play(Attack,m);
            const auto found = mates(without,plies-at.plies);
            without.undo(Attack,m);
            if (found.value_or(false)) return true;
            open |= !found;
        }
    }
    if (open) return std::nullopt;
    return false;
}
}  // namespace tsume
