#include "session.hpp"
#include "attempt.hpp"
#include "../engine.hpp"
#include <algorithm>
#include <tuple>

namespace tsume {
using namespace search;

namespace {
using Position = std::tuple<Key,Key,Hand>; // of one side to move: men in play never change
Position position(const Board& b) { return {b.key,second_key(b),b.hand[Attack]}; }

// Most wrong checks are refuted within this many nodes.
constexpr std::uint64_t FirstTry = 1'000;

struct Candidate {
    Move move;
    Board board;    // after it
    int tier;       // 0: a man on the board moves. A drop: its distance from the king
    int checks;
    bool mates = false;
};

// Moves on the board before drops, as in the tree: a drop in the way of a
// check from afar is worth showing only where nothing else helps. Among the
// drops the nearest comes first, since one further away may merely put off
// the drop which saves the king. Then the fewer checks are left the better,
// none at all being an escape in plain sight. USI order for the rest.
std::vector<Candidate> candidates(const Board& b) {
    std::vector<Candidate> list;
    for (Move m : in_usi_order(b,Defend)) {
        Board child = b;
        child.play(Defend,m);
        MoveList checks;
        child.generate(Attack,checks);
        list.push_back({m,child,m.is_drop() ? distance(b.king[Defend],m.to()) : 0,checks.size});
    }
    std::stable_sort(list.begin(),list.end(),[](const Candidate& x, const Candidate& y) {
        return std::pair(x.tier,x.checks)<std::pair(y.tier,y.checks);
    });
    return list;
}
}  // namespace

// Every legal reply counts, since futility never decides whether there is a
// mate. For the same reason a drop after which there is none is not futile:
// taking it back off the board leaves the attacker no more than taking it.
//
// The tables of the second engine go on from one question to the next, and
// from rule B and the idle men if they were asked for in the same question.
void Session::find_escapes(const Ask& ask, Reply& reply) {
    auto& out = reply.escapes;
    const auto& tree = reply.tree;
    auto& e = *engine;
    out.asked = true;
    const auto limit = ask.nodes ? std::min(ask.nodes,Escapes::MaxNodes) : Escapes::MaxNodes;
    std::vector<int> stored;
    std::map<Position,Escapes::Answer> settled; // the defender to move
    std::map<Position,bool> mates;              // the attacker to move, from the tree
    auto ask_mate = [&](const Board& b, Side turn, std::uint64_t nodes) {
        const Reply a = mate_after(b,nodes,!side_used,false,turn);
        out.searched += a.nodes;
        ++out.questions;
        if (a.reason=="memory") throw std::bad_alloc();
        return a;
    };
    auto settle = [&](const Board& b, const Tree::Edge& edge, int left) {
        Escapes::Answer answer;
        std::string why = "nodes";
        auto list = candidates(b);
        for (auto& c : list) c.mates = mates.count(position(c.board));
        const Candidate* best = nullptr;
        // Only what comes before the best one so far is of interest.
        auto open = [&](const Candidate& c) { return !c.mates && (!best || c.tier<best->tier); };
        auto round = [&](std::uint64_t nodes) {
            for (auto& c : list) {
                if (!open(c)) continue;
                const auto verdict = c.checks ? ask_mate(c.board,Attack,nodes).verdict : Reply::NoMate;
                if (verdict==Reply::NoMate) { best = &c; return; }
                c.mates = verdict==Reply::Mate;
            }
        };
        auto undecided = [&] { return std::any_of(list.begin(),list.end(),open); };
        const auto first = std::min(FirstTry,limit);
        round(first);
        // One question for all of them, before each has the whole allowance.
        // Where there is no mate its tables then point to the easy replies.
        auto whole = Reply::NoMate;
        if (!best && undecided()) {
            const Reply a = ask_mate(b,Defend,limit);
            whole = a.verdict;
            if (!a.reason.empty()) why = a.reason;
        }
        if (whole==Reply::Mate) for (auto& c : list) c.mates = true;
        // Without an answer to it only the cheap rounds are left.
        const auto most = whole==Reply::NoMate ? limit : limit/30;
        for (auto nodes=first; undecided() && nodes<most;) {
            nodes = nodes*100<=most ? nodes*30 : most;
            round(nodes);
        }
        if (best) {
            answer.state = Escapes::Escape;
            answer.reply = best->move;
            answer.checks = best->checks;
            return answer;
        }
        if (undecided()) {
            answer.reason = why;
            return answer;
        }
        answer.state = Escapes::Mate;
        answer.reply = edge.reply;
        int over = left, plies = 0;
        const auto before = e.budget.stats.nodes;
        e.budget.limits.nodes = before+limit;
        e.path.clear();
        answer.reason = attempt([&] { TreeBuilder(e,reply.tree).measure(b,over,plies,answer.reply); });
        out.searched += e.budget.stats.nodes-before;
        if (answer.reason=="memory") throw std::bad_alloc();
        if (plies) answer.plies = plies+1;
        else answer.over = over+1;
        return answer;
    };
    out.reason = attempt([&] {
        stored = tree.stored_nodes();
        // What the tree has proved already: mates of a known length.
        for (const auto& n : tree.nodes) {
            if (n.turn==Attack) {
                mates[position(n.board)] = true;
                for (const auto& x : n.edges) if (x.next<0 && x.mate) {
                    Board b = n.board;
                    b.play(Attack,x.move);
                    settled[position(b)] = {Escapes::Mate,x.reply,0,x.plies,0,{}};
                }
            } else for (const auto& x : n.edges) if (n.longest(x)) {
                settled[position(n.board)] = {Escapes::Mate,x.move,0,n.plies+1,0,{}};
                break;
            }
        }
        for (int id : stored) {
            const auto& n = tree.nodes[id];
            if (n.turn!=Attack) continue;
            for (int i=0; i<int(n.edges.size()); ++i) {
                const auto& x = n.edges[i];
                if (x.next>=0) continue;
                Board b = n.board;
                b.play(Attack,x.move);
                const auto key = position(b);
                auto it = settled.find(key);
                if (it==settled.end()) {
                    ++out.positions;
                    it = settled.emplace(key,settle(b,x,n.left-1)).first;
                }
                auto& answer = out.answers[{id,i}] = it->second;
                // Where only a bound is known, each check has its own from the tree, and the reply that goes with it.
                if (answer.state==Escapes::Mate && !answer.plies) {
                    answer.reply = x.reply;
                    answer.over = std::max(answer.over,n.left);
                }
            }
        }
        out.visited = true;
    });
    if (out.visited) return;
    // Out of memory: every other check is there as an open one. The tables go first.
    side.reset();
    settled.clear();
    mates.clear();
    if (stored.empty()) stored = tree.stored_nodes();
    for (int id : stored) {
        const auto& n = tree.nodes[id];
        for (int i=0; n.turn==Attack && i<int(n.edges.size()); ++i)
            if (n.edges[i].next<0) out.answers.try_emplace({id,i},Escapes::Answer{Escapes::Open,{},0,0,0,out.reason});
    }
}
}  // namespace tsume
