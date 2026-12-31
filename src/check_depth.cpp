#include "check_depth.hpp"
#include "transposition.hpp"
#include <algorithm>

namespace tsume {
using search::position_key;

namespace {
struct OutOfNodes {};
}  // namespace

CheckDepth::Place CheckDepth::place(const Board& b, Side turn) { return {position_key(b.key,turn),b.hand[Attack]}; }

CheckDepth::Entry* CheckDepth::entry(const Place& p) {
    if (table.size()<MaxTable) return &table[p];
    auto it = table.find(p);
    return it==table.end() ? nullptr : &it->second;
}

int CheckDepth::on_path(const Place& p) const {
    auto it = std::find(path.begin(),path.end(),p);
    return it==path.end() ? -1 : int(it-path.begin());
}

void CheckDepth::enter() {
    if (limit && used>=limit) throw OutOfNodes{};
    ++used;
}

// Can the attacker force this many checks, or with Mate a mate within them?
// A refutation is kept if it used no repetition of a place above this one.
// Longer paths only add repetitions, which only ever hurt the attacker.
template<bool Mate>
CheckDepth::Answer CheckDepth::attack(Board& b, int checks) {
    if (!checks) return {!Mate,Free};
    const Place here = place(b,Attack);
    const int at = int(path.size())-1;
    std::uint16_t hint = 0;
    if (auto it = table.find(here); it!=table.end()) {
        if (Mate ? checks<=it->second.no_mate : checks>=it->second.refuted) return {false,Free};
        hint = it->second.best;
    }
    MoveList moves;
    b.generate(Attack,moves);
    if (hint) {
        auto it = std::find_if(moves.begin(),moves.end(),[&](Move m) { return m.code==hint; });
        if (it!=moves.end()) std::rotate(moves.begin(),it,it+1);
    }
    int from = Free;
    for (Move m : moves) {
        if (!Mate && checks==1) {
            // Any check that is not a repetition will do.
            const int seen = on_path({position_key(b.key_after(Attack,m),Defend),b.hand_after(Attack,m)});
            if (seen<0) return {true,Free};
            from = std::min(from,seen);
            continue;
        }
        enter();
        b.play(Attack,m);
        const Place next = place(b,Defend);
        const int seen = on_path(next);
        Answer a{false,seen};
        if (seen<0) {
            path.push_back(next);
            a = defend<Mate>(b,checks);
            path.pop_back();
        }
        b.undo(Attack,m);
        if (a.yes) {
            if (auto* e = entry(here)) e->best = m.code;
            return {true,Free};
        }
        from = std::min(from,a.from);
    }
    if (from>=at) {
        if (auto* e = entry(here)) {
            if (Mate) e->no_mate = std::uint8_t(std::max<int>(e->no_mate,checks));
            else e->refuted = std::uint8_t(std::min<int>(e->refuted,checks));
        }
        from = Free;
    }
    return {false,from};
}

// After one of the checks.
template<bool Mate>
CheckDepth::Answer CheckDepth::defend(Board& b, int checks) {
    if (!Mate && checks==1) return {true,Free};
    if (Mate && checks==1) return {!b.has_evasion(),Free};
    MoveList moves;
    b.generate(Defend,moves);
    // Try first what was already refuted.
    std::stable_partition(moves.begin(),moves.end(),[&](Move m) {
        auto it = table.find({position_key(b.key_after(Defend,m),Attack),b.hand[Attack]});
        return it!=table.end() && (Mate ? checks-1<=it->second.no_mate : checks-1>=it->second.refuted);
    });
    for (Move m : moves) {
        enter();
        b.play(Defend,m);
        const Place next = place(b,Attack);
        const int seen = on_path(next);
        Answer a{false,seen}; // no more checks from there on
        if (seen<0) {
            path.push_back(next);
            a = attack<Mate>(b,checks-1);
            path.pop_back();
        }
        b.undo(Defend,m);
        if (!a.yes) return a;
    }
    return {true,Free};
}

CheckDepth::Result CheckDepth::solve(const Board& root, int cap, std::uint64_t nodes) {
    Result r;
    Board b = root;
    b.search_ply = 0;
    used = 0;
    limit = nodes;
    path.assign(1,place(b,Attack));
    try {
        while (r.checks<cap) {
            if (!attack<false>(b,r.checks+1).yes) {
                r.exact = true;
                r.mate = false; // it would be worth any number of checks
                break;
            }
            ++r.checks;
        }
        if (!r.exact) {
            r.capped = true;
            bool mate = false;
            for (int n=1; n<=cap && !mate; ++n) mate = attack<true>(b,n).yes;
            r.mate = mate;
        }
    } catch (OutOfNodes) {
        r.stopped = true;
    }
    r.nodes = used;
    return r;
}
}  // namespace tsume
