#include "pawn_route.hpp"
#include <algorithm>
#include <limits>
#include <string>
#include <string_view>

namespace tsume {
using namespace search;

namespace {
bool within(PawnRoute::Engine& e, Board b, Side turn, int plies) {
    return plies>=int(turn==Attack) && e.can(b,turn,score(plies),0);
}
bool pawn_drop(Move m) { return m.is_drop() && m.before==Pawn; }
}  // namespace

// False if the search ran out of something. Its tables stay valid.
template<class Search>
bool PawnRoute::ask(Engine& e, bool pawn_mate, Search&& search) {
    struct Restore {
        bool before = switches.pawn_mate;
        ~Restore() { switches.pawn_mate = before; }
    } restore;
    switches.pawn_mate = pawn_mate;
    why = "nodes";
    try {
        return e.try_nodes(nodes ? nodes : std::numeric_limits<std::uint64_t>::max()/2,search);
    } catch (Stop stop) {
        for (std::string_view r : {"nodes","depth","proof size","proof memory","wide line"})
            if (r==stop.reason) {
                e.path.clear();
                why = r;
                return false;
            }
        throw; // interrupted, or a contradiction
    }
}

void PawnRoute::find(std::span<const Node> positions, int plies) {
    std::vector<int> open;
    for (int i=0; i<int(positions.size()); ++i) {
        const auto& n = positions[i];
        const auto bound = [&] { return (length ? length-2 : plies)-(n.ply-1); };
        if (bound()<1) break;
        std::vector<std::pair<std::string,Move>> checks;
        if (!ask(free,true,[&] {
            MoveList moves;
            n.board.generate(Attack,moves);
            for (Move m : moves) checks.emplace_back(m.usi(),m);
        })) return;
        std::sort(checks.begin(),checks.end(),[](auto& a, auto& b) { return a.first<b.first; });
        for (const auto& [name,m] : checks) {
            Board b = n.board;
            b.play(Attack,m);
            int left = bound()-1, low = 0; // after the check
            if (left<0) break;
            bool mates = false;
            if (!ask(free,true,[&] {
                mates = within(free,b,Defend,left);
                while (mates && low<left) {
                    const int mid = low+(left-low)/4*2;
                    if (within(free,b,Defend,mid)) left = mid;
                    else low = mid+2;
                }
            })) {
                open.push_back(n.ply);
                continue;
            }
            if (!mates) continue;
            const bool correct = std::find(n.correct.begin(),n.correct.end(),m)!=n.correct.end();
            if (correct) {
                if (left+1>=n.plies) continue;
            } else if (!left) {
                // Every other mate in one is a real one.
                if (!pawn_drop(m)) continue;
            } else {
                bool legal = false;
                if (!ask(real,false,[&] { legal = within(real,b,Defend,left); })) {
                    open.push_back(n.ply);
                    continue;
                }
                if (legal) continue;
            }
            length = n.ply+left;
            node = i;
            move = m;
            direct = correct || !left;
        }
    }
    // A check at a later ply cannot make a shorter way.
    complete = std::none_of(open.begin(),open.end(),[&](int ply) { return !length || ply<=length; });
    if (!length) return;
    const auto& n = positions[node];
    Board b = n.board;
    b.play(Attack,move);
    // Any line will do if none ends in the drop, or if that takes too long.
    for (bool drop : {true,false}) {
        line.assign(1,move);
        seen.clear();
        bool found = false;
        if (ask(free,true,[&] {
            Board copy = b;
            surplus = free.can(copy,Defend,score(length-n.ply,true),0);
            found = best_line(b,Defend,length-n.ply,line,drop);
        })) {
            if (found) return;
        } else if (drop) ending = why;
    }
    line.clear();
    if (ending.empty()) ending = why;
}

// Append a longest defence against the quickest mates.
bool PawnRoute::best_line(Board b, Side turn, int plies, std::vector<Move>& moves, bool drop) {
    if (!plies) return !drop || pawn_drop(moves.back());
    // On an optimal line the position determines the length left.
    if (!seen.emplace(position_key(b.key,turn),b.hand[Attack]).second) return false;
    if (seen.size()>widest) throw Stop{"wide line"};
    for (Move m : free.optimal_moves(b,turn,score(plies,surplus))) {
        Board child = b;
        child.play(turn,m);
        moves.push_back(m);
        if (best_line(child,other(turn),plies-1,moves,drop)) return true;
        moves.pop_back();
    }
    return false;
}
}  // namespace tsume
