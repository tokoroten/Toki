#include "session.hpp"
#include "attempt.hpp"
#include "../idle.hpp"
#include <algorithm>
#include <set>
#include <utility>

namespace tsume {
using namespace search;

namespace {
Board after(Board b, Side turn, Move m) {
    b.play(turn,m);
    return b;
}

// The attacker keeps a piece, in the main line or by one of several last checks.
bool leaves_piece(const Region& r) {
    if (!r.nodes[0].clean) return true;
    if (r.nodes[0].plies<3) return false;
    return std::any_of(r.nodes.begin(),r.nodes.end(),[&](const Region::Node& n) {
        return n.main && n.turn==Attack && n.plies==1 && n.edges.size()>1 &&
               std::any_of(n.edges.begin(),n.edges.end(),[&](const Region::Edge& x) {
                   return r.nodes[x.to].board.hand[Attack]!=0;
               });
    });
}

// Several checks are correct at n. Do they count as one move?
enum class Tie { Excused, Flaw, Drops };
Tie tie(const Region& r, const Region::Node& n) {
    const auto& x = n.edges;
    const Move first = x[0].move;
    auto all = [&](auto test) { return std::all_of(x.begin(),x.end(),[&](const Region::Edge& e) { return test(e.move); }); };
    const bool drops = all([&](Move m) { return m.is_drop() && m.before==first.before; });
    if (n.plies==1)
        // The last check may be any check by the same man.
        return drops || (!first.is_drop() && all([&](Move m) { return !m.is_drop() && m.from()==first.from(); }))
                   ? Tie::Excused : Tie::Flaw;
    if (drops) {
        // A line piece from further away. Whether the lines merge again
        // takes more than the region.
        if (first.before!=Lance && first.before!=Bishop && first.before!=Rook) return Tie::Flaw;
        const int k = n.board.king[Defend];
        auto direction = [&](Move m) {
            auto sign = [](int v) { return (v>0)-(v<0); };
            return std::pair(sign(file(m.to())-file(k)),sign(rank(m.to())-rank(k)));
        };
        return all([&](Move m) { return direction(m)==direction(first); }) ? Tie::Drops : Tie::Flaw;
    }
    if (x.size()!=2 || first.is_drop() || x[1].move.is_drop() || first.from()!=x[1].move.from() ||
        first.to()!=x[1].move.to()) return Tie::Flaw;
    // Promoted or not, the same replies must take the piece at once.
    std::vector<Move> replies[2];
    for (int i : {0,1}) {
        const auto& child = r.nodes[x[i].to];
        for (const auto& d : child.edges) if (r.candidate(child,d)) {
            if (d.move.is_drop() || d.move.to()!=first.to()) return Tie::Flaw;
            replies[i].push_back(d.move);
        }
        std::sort(replies[i].begin(),replies[i].end(),[](Move a, Move b) { return a.usi()<b.usi(); });
    }
    auto same = [](Move a, Move b) { return a.usi()==b.usi(); }; // the piece taken differs
    return !replies[0].empty() && std::equal(replies[0].begin(),replies[0].end(),replies[1].begin(),replies[1].end(),same)
               ? Tie::Excused : Tie::Flaw;
}

// Where rule B looks at ties: before the last check, or at a mate in one.
bool counts(const Region& r, const Region::Node& n) {
    return n.main && n.turn==Attack && (n.plies>=3 || r.nodes[0].plies==1);
}

// A flaw which no exception lifts.
bool flawed(const Region& r) {
    return leaves_piece(r) || std::any_of(r.nodes.begin(),r.nodes.end(),[&](const Region::Node& n) {
        return counts(r,n) && n.edges.size()>1 && tie(r,n)==Tie::Flaw;
    });
}
}  // namespace

// Can the position b, by default the defender's to move, be mated at all? Every reply counts, since
// futility never decides that. The tables go on from the last such question.
Reply Session::mate_after(const Board& b, std::uint64_t nodes, bool fresh, bool line, Side turn) {
    if (!side) side = std::make_unique<Session>(hash);
    Ask ask;
    ask.nodes = nodes;
    ask.keep = !fresh;
    ask.only_verdict = !line;
    side_used = true;
    Reply r = side->ask(b,turn,ask);
    // Never a mere open question: a contradiction in the search.
    if (r.verdict==Reply::Error) throw Contradiction(r.reason);
    return r;
}

// Yes or no only. First whatever the region already tells. Then every wrong
// check gets a few nodes, and those left open get more in the next round, so
// that one hard refutation does not delay an easy mate. The tables go on.
// Few and far apart rounds were the fastest, since each one searches anew
// what the last one had in progress.
void Session::find_yozume(const Ask& ask, Reply& reply) {
    auto& any = reply.any;
    const auto& r = reply.region;
    if (ask.first_flaw && leaves_piece(r)) {
        any.reason = "flawed";
        return;
    }
    any.asked = true;
    std::vector<AnyYozume::Item> left;
    std::set<std::tuple<Key,Key,Hand>> seen;
    auto found = [&](const AnyYozume::Item& item) {
        any.state = AnyYozume::Yes;
        any.witness = item;
    };
    for (int i=0; i<int(r.nodes.size()); ++i) {
        const auto& n = r.nodes[i];
        if (!counts(r,n)) continue;
        if (n.edges.size()>1) {
            AnyYozume::Item item{i,{},false};
            for (const auto& x : n.edges) item.moves.push_back(x.move);
            const Tie t = tie(r,n);
            if (t==Tie::Flaw) return found(item);
            if (t==Tie::Drops) any.drops.push_back(std::move(item));
        }
        if (n.plies<3) continue;
        MoveList moves;
        n.board.generate(Attack,moves);
        for (Move m : moves) {
            if (std::any_of(n.edges.begin(),n.edges.end(),[&](const Region::Edge& x) { return x.move==m; })) continue;
            const Board b = after(n.board,Attack,m);
            if (seen.emplace(b.key,second_key(b),b.hand[Attack]).second) left.push_back({i,{m},true});
        }
    }
    bool fresh = true;
    for (std::uint64_t allowance = 300; !left.empty(); allowance *= 300) {
        const bool last = ask.nodes ? allowance>=ask.nodes : allowance>=(1ull<<40);
        std::vector<AnyYozume::Item> open;
        for (auto& item : left) {
            const auto& n = r.nodes[item.region];
            const auto a = mate_after(after(n.board,Attack,item.moves[0]),last ? ask.nodes : allowance,fresh,false);
            fresh = false;
            any.searched += a.nodes;
            ++any.questions;
            if (a.verdict==Reply::Mate) return found(item);
            if (a.verdict!=Reply::NoMate) open.push_back(std::move(item));
        }
        left = std::move(open);
        if (last) break;
    }
    any.unknown = std::move(left);
    any.state = any.unknown.empty() && any.drops.empty() ? AnyYozume::No : AnyYozume::Open;
}

bool Session::has_flaw(const Reply& r) {
    return flawed(r.region) || (r.any.asked && r.any.state==AnyYozume::Yes) || r.idle.men ||
           std::any_of(r.yozume.nodes.begin(),r.yozume.nodes.end(),[](const Yozume::Node& n) { return !n.mates.empty(); });
}

// The first flaw in order of cost. Empty if there is none, "open" if
// something is undecided.
std::string Session::first_flaw(const Reply& reply) {
    if (leaves_piece(reply.region)) return reply.region.nodes[0].clean ? "finalAmari" : "amari";
    if (reply.any.state==AnyYozume::Yes) return "yozume";
    if (reply.idle.men) return "inert";
    return reply.any.state==AnyYozume::Open || !reply.idle.asked || reply.idle.open ? "open" : "";
}

void Session::list_yozume(const Ask& ask, Reply& reply) {
    auto& y = reply.yozume;
    const auto& r = reply.region;
    y.asked = true;
    bool fresh = true;
    for (int i=0; i<int(r.nodes.size()); ++i) {
        const auto& n = r.nodes[i];
        if (!n.main || n.turn!=Attack || n.plies<3) continue;
        y.nodes.push_back({i,0,{},{},{}});
        auto& at = y.nodes.back();
        MoveList moves;
        n.board.generate(Attack,moves);
        at.checks = moves.size;
        if (number(n.board.hand[Attack],Pawn)) {
            const KeepSwitches keep;
            switches.pawn_mate = true;
            MoveList all;
            n.board.generate(Attack,all);
            for (Move m : all) if (!moves.find(m.code)) at.pawn.push_back(m);
        }
        for (Move m : moves) {
            if (std::any_of(n.edges.begin(),n.edges.end(),[&](const Region::Edge& x) { return x.move==m; })) continue;
            auto a = mate_after(after(n.board,Attack,m),ask.nodes,fresh);
            fresh = false;
            y.searched += a.nodes;
            if (a.verdict==Reply::NoMate) continue;
            if (a.verdict!=Reply::Mate) { at.unknown.push_back(m); continue; }
            std::vector<Move> pv;
            if (a.complete) {
                pv.push_back(m);
                pv.insert(pv.end(),a.pv.begin(),a.pv.end());
            }
            at.mates.push_back({m,std::move(pv)});
            // It is longer than the node, or it would be correct. Nothing excuses that.
            if (ask.first_flaw) return;
        }
    }
    y.visited = true;
    y.complete = std::all_of(y.nodes.begin(),y.nodes.end(),[](const Yozume::Node& n) { return n.unknown.empty(); });
}

void Session::find_idle(const Board& pos, const Ask& ask, Reply& reply) {
    auto& idle = reply.idle;
    auto& e = *engine;
    idle.asked = idle.visited = true;
    const int plies = int(reply.pv.size());
    const auto before = e.budget.stats.nodes;
    auto allow = [&] { e.budget.limits.nodes = ask.nodes ? e.budget.stats.nodes+ask.nodes : 0; };
    e.archive.enabled = false;
    e.path.clear();
    IdleSearch search(e,pos,plies);
    auto& men = search.men;
    allow();
    idle.reason = attempt([&] {
        // Most men are settled by the region alone, which is known.
        for (const auto& n : reply.region.nodes) {
            men.see(n.board);
            for (const auto& x : n.edges) men.play(x.move);
        }
        for (const auto& n : reply.region.nodes) {
            if (n.turn!=Attack || !men.idle()) continue;
            IdleSearch::Check at{n.board,n.plies,{}};
            for (const auto& x : n.edges) at.correct.push_back(x.move);
            search.wrong_checks(at);
        }
        if (!search.solution()) throw Stop{"node cap"};
    });
    const bool whole = idle.reason.empty();
    bool fresh = true;
    const int cap = std::max(ask.idle_cap,plies);
    for (Bits left = men.idle(); left;) {
        const int square = pop(left);
        allow();
        e.path.clear();
        std::optional<bool> active;
        const auto why = attempt([&] {
            active = search.prevents(square,[&](const Board& b, int before) -> std::optional<bool> {
                // Ask first whether it mates at all, mostly refuted at once.
                const int most = cap-before-1;
                const Reply a = mate_after(b,ask.nodes,fresh);
                fresh = false;
                idle.searched += a.nodes;
                if (a.verdict==Reply::NoMate) return false;
                return (a.verdict==Reply::Mate && a.complete && int(a.pv.size())<=most) || search.within(b,Defend,most);
            });
        });
        if (active.value_or(false)) men.use(bit(square));
        else if (!active || !whole) {
            idle.open |= bit(square);
            if (idle.reason.empty()) idle.reason = why.empty() ? "nodes" : why;
        } else {
            idle.men |= bit(square);
            if (ask.first_flaw && left) { idle.visited = false; break; }
        }
    }
    idle.complete = idle.visited && !idle.open;
    idle.searched += e.budget.stats.nodes-before;
}
}  // namespace tsume
