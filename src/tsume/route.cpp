#include "session.hpp"
#include "attempt.hpp"
#include "../pawn_route.hpp"
#include <algorithm>
#include <map>
#include <set>

namespace tsume {
namespace {
// The way there is kept as a step and the ways before it. Whole paths would
// grow with the square of the length.
struct Way { int node; bool on_line; int ply; int step; Move move; };
struct Steps {
    struct Step { int before; Move move; };
    std::vector<Step> all;
    std::vector<Move> path(const Way& w) const {
        std::vector<Move> moves;
        for (int i=w.step; i>=0; i=all[i].before) moves.push_back(all[i].move);
        std::reverse(moves.begin(),moves.end());
        return moves;
    }
};

// The attacker's positions of the main region from the root down. In each
// ply the displayed line comes first, then the order of its moves.
std::vector<Way> attack_nodes(const Region& r, Steps& steps) {
    std::vector<Way> found, level{{0,true,0,-1,{}}};
    while (!level.empty()) {
        std::vector<Way> next;
        std::set<int> seen;
        for (auto& w : level) {
            if (!seen.insert(w.node).second) continue;
            auto follow = [&](const Way& from) {
                const auto& n = r.nodes[from.node];
                const Move shown = from.on_line && from.ply<int(r.line.size()) ? r.line[from.ply] : Move{};
                std::vector<Way> ways;
                for (const auto& x : n.edges) if (r.candidate(n,x)) {
                    ways.push_back({x.to,x.move==shown,from.ply+1,int(steps.all.size()),x.move});
                    steps.all.push_back({from.step,x.move});
                }
                std::sort(ways.begin(),ways.end(),[&](const Way& a, const Way& b) {
                    return std::pair(!a.on_line,line_key(a.move))<std::pair(!b.on_line,line_key(b.move));
                });
                return ways;
            };
            if (r.nodes[w.node].plies>1)
                for (const auto& check : follow(w))
                    for (auto& reply : follow(check)) next.push_back(std::move(reply));
            found.push_back(std::move(w));
        }
        // A position met twice belongs to the displayed line if it can.
        std::map<int,Way> shown;
        for (const auto& w : next) if (w.on_line) shown.emplace(w.node,w);
        for (auto& w : next) if (auto it = shown.find(w.node); it!=shown.end()) w = it->second;
        level = std::move(next);
    }
    return found;
}
}  // namespace

void Session::find_route(const Ask& ask, Reply& reply) {
    auto& route = reply.route;
    const auto& r = reply.region;
    auto& e = *engine;
    Steps steps;
    const auto ways = attack_nodes(r,steps);
    std::vector<PawnRoute::Node> nodes;
    std::vector<Move> shown;
    for (const auto& way : ways) {
        const auto& n = r.nodes[way.node];
        const int ply = way.ply+1;
        nodes.push_back({n.board,ply,n.plies,{}});
        for (const auto& x : n.edges) nodes.back().correct.push_back(x.move);
        shown.push_back(way.on_line ? r.line[ply-1] :
            *std::min_element(nodes.back().correct.begin(),nodes.back().correct.end(),
                              [](Move a, Move b) { return line_key(a)<line_key(b); }));
    }
    if (!side) side = std::make_unique<Session>(hash);
    const KeepSwitches keep;
    Ask loose;
    loose.rule = ask.rule;
    loose.switches = ask.switches;
    loose.switches.pawn_mate = true;
    side->prepare(r.nodes[0].board,loose);
    switches.pawn_mate = false;
    e.archive.enabled = false;
    e.path.clear();
    e.budget.limits.nodes = 0; // each question has its own allowance on either side
    const auto before = e.budget.stats.nodes;
    PawnRoute found(e,*side->engine,ask.nodes);
    route.reason = attempt([&] { found.find(nodes,int(reply.pv.size())); });
    route.searched = e.budget.stats.nodes-before+side->engine->budget.stats.nodes;
    route.asked = route.reason.empty();
    route.complete = found.complete;
    if (!found.length) return;
    const auto& way = ways[found.node];
    route.length = found.length;
    route.region = way.node;
    route.ply = nodes[found.node].ply;
    route.move = found.move;
    route.main = shown[found.node];
    route.direct = found.direct;
    route.on_line = way.on_line;
    route.path = steps.path(way);
    route.ending = found.ending;
    route.line = std::move(found.line);
}
}  // namespace tsume
