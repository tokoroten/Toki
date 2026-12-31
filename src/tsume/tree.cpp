#include "tree.hpp"
#include "../engine.hpp"
#include <algorithm>
#include <map>
#include <numeric>
#include <tuple>

namespace tsume {
using namespace search;

std::vector<Move> in_usi_order(const Board& b, Side turn) {
    MoveList list;
    b.generate(turn,list);
    std::vector<std::pair<std::string,Move>> named;
    for (Move m : list) named.emplace_back(m.usi(),m);
    std::sort(named.begin(),named.end(),[](auto& x, auto& y) { return x.first<y.first; });
    std::vector<Move> moves;
    for (auto& [name,m] : named) moves.push_back(m);
    return moves;
}

namespace {
Board after(Board b, Side turn, Move m) {
    b.play(turn,m);
    return b;
}
}  // namespace

std::pair<std::string,bool> line_key(Move m) {
    auto s = m.usi();
    const bool plain = s.back()!='+';
    if (!plain) s.pop_back();
    return {s,plain};
}

bool Tree::Node::mated() const {
    return turn==Defend && std::all_of(edges.begin(),edges.end(),[](const Edge& x) { return x.useless; });
}

bool Tree::candidate(const Node& n, const Edge& x) const {
    return n.longest(x) && (n.turn==Attack || n.amari || !nodes[x.next].amari);
}

bool Tree::stored(const Node& n, const Edge& x) const {
    return !x.useless && (n.turn==Attack || !n.longest(x) || candidate(n,x));
}

std::vector<int> Tree::stored_nodes() const {
    std::vector<int> order, todo{0};
    std::vector<bool> seen(nodes.size());
    while (!todo.empty()) {
        const int id = todo.back();
        todo.pop_back();
        if (seen[id]) continue;
        seen[id] = true;
        order.push_back(id);
        const auto& n = nodes[id];
        for (auto x=n.edges.rbegin(); x!=n.edges.rend(); ++x)
            if (x->next>=0 && stored(n,*x)) todo.push_back(x->next);
    }
    return order;
}

bool TreeBuilder::within(const Board& b, Side turn, int plies) {
    if (plies<(turn==Attack)) return false;
    Board copy = b;
    return e.can(copy,turn,score(plies),0);
}

// The shortest mate, known to take from low to high plies.
int TreeBuilder::exact(const Board& b, Side turn, int low, int high) {
    // A long reply is usually as long as it may be.
    if (high-low>=4 && !within(b,turn,high-2)) return high;
    while (low<high) {
        const int mid = low+(high-low)/4*2;
        if (within(b,turn,mid)) high = mid;
        else low = mid+2;
    }
    return low;
}

bool TreeBuilder::futile(const Board& b, Move m, int plies) {
    return e.useless(b,m,score(plies));
}

int TreeBuilder::enter(const Board& b, Side turn, int left, int plies, bool& fresh) {
    // left also tells whose turn it is.
    auto [it,added] = known.try_emplace({position_key(b.key,turn),second_key(b),b.hand[Attack],left},int(tree.nodes.size()));
    fresh = added;
    if (!fresh) {
        ++tree.shared;
        return it->second;
    }
    if (tree.nodes.size()>=MaxNodes) throw Stop{"node cap"};
    tree.nodes.push_back({b,turn,plies,false,false,{},left});
    return it->second;
}

int TreeBuilder::attack(const Board& b, int left, int plies) {
    bool fresh;
    const int id = enter(b,Attack,left,plies,fresh);
    if (!fresh) return id;
    std::vector<Tree::Edge> edges;
    for (Move m : in_usi_order(b,Attack)) edges.push_back(check(b,m,left-1,plies-1));
    tree.nodes[id].edges = std::move(edges);
    return id;
}

// After a check at a mate in plies+1, with left plies allowed.
Tree::Edge TreeBuilder::check(const Board& parent, Move m, int left, int plies) {
    const Board b = after(parent,Attack,m);
    Tree::Edge x{m};
    if (within(b,Defend,plies)) {
        x.plies = plies+1;
        x.next = defence(b,left,plies);
    } else if (left>plies && within(b,Defend,left)) {
        const int longer = exact(b,Defend,plies+2,left);
        x.plies = longer+1;
        x.reply = resistance(b,longer);
    } else {
        x.mate = false;
        x.reply = escape(b,left);
    }
    return x;
}

int TreeBuilder::defence(const Board& b, int left, int plies) {
    bool fresh;
    const int id = enter(b,Defend,left,plies,fresh);
    if (!fresh) return id;
    std::vector<Tree::Edge> edges;
    // Measure every reply before going into any of them.
    for (Move m : in_usi_order(b,Defend)) {
        Tree::Edge x{m};
        x.useless = futile(b,m,plies);
        if (!x.useless) {
            const Board child = after(b,Defend,m);
            if (!within(child,Attack,plies-1)) throw Stop{"reply outlasts its node"};
            x.plies = exact(child,Attack,1,plies-1)+1;
        }
        edges.push_back(x);
    }
    for (auto& x : edges)
        if (!x.useless) x.next = attack(after(b,Defend,x.move),left-1,x.plies-1);
    tree.nodes[id].edges = std::move(edges);
    return id;
}

// The first reply in USI order among those which make a mate longest.
Move TreeBuilder::resistance(const Board& b, int plies) {
    for (Move m : in_usi_order(b,Defend))
        if (!futile(b,m,plies) && !within(after(b,Defend,m),Attack,plies-3)) return m;
    throw Stop{"no longest reply"};
}

// The reply by which there is no mate within left plies: the first in USI
// order which is not an interposition drop, else the first effective drop on
// the square nearest to the king.
Move TreeBuilder::escape(const Board& b, int left) {
    const auto replies = in_usi_order(b,Defend);
    for (Move m : replies)
        if (!m.is_drop() && !within(after(b,Defend,m),Attack,left-1)) return m;
    int base = 0;
    for (Move m : replies)
        if (!m.is_drop()) base = std::max(base,exact(after(b,Defend,m),Attack,1,left-1)+1);
    for (int away=1; away<9; ++away) {
        int next = base;
        for (Move m : replies) {
            if (!m.is_drop() || distance(b.king[Defend],m.to())!=away) continue;
            Board copy = b;
            if (e.neutral(copy,m,score(base),0)) continue;
            const Board child = after(b,Defend,m);
            if (!within(child,Attack,left-1)) return m;
            next = std::max(next,exact(child,Attack,1,left-1)+1);
        }
        base = next;
    }
    throw Stop{"no refuting reply"};
}

void TreeBuilder::measure(const Board& b, int& over, int& plies, Move& reply) {
    int high = over+2;
    for (int step=2; !within(b,Defend,high); step*=2) {
        over = high;
        high += step;
        if (high>=MaxPly/2) throw Stop{"depth"};
    }
    const int length = exact(b,Defend,over+2,high);
    reply = resistance(b,length);
    plies = length;
}

// Every legal reply once more, from the attack map alone.
bool TreeBuilder::all_replies(const Tree::Node& n) const {
    const Board& b = n.board;
    std::vector<std::uint16_t> moves, listed;
    auto safe = [&](Move m) {
        const Board child = after(b,Defend,m);
        return !child.checkers(Defend);
    };
    for (int to=0; to<81; ++to) {
        if (!b.cell[to]) {
            for (int p=Pawn; p<=Rook; ++p) {
                if (!number(b.hand[Defend],p) || !b.can_drop(Defend,p,to)) continue;
                const Move m = Move::drop(p,to);
                // Only with an attacking king on the board.
                if (p==Pawn && !switches.pawn_mate && b.king[Attack]!=None && to+9==b.king[Attack] && b.pawn_mate(Defend,to)) continue;
                if (safe(m)) moves.push_back(m.code);
            }
        } else if (b.side[Defend] & bit(to)) continue;
        for (Bits from=b.attackers(to,Defend); from;) {
            const int s = pop(from), p = b.at(s), taken = b.cell[to] ? b.at(to) : 0;
            if (taken==King) continue;
            const bool may = p<King && p!=Gold && ((table::zone[Defend] & bit(s)) || (table::zone[Defend] & bit(to)));
            const Move plain(s,to,p,taken);
            if (!safe(plain)) continue;
            if (may) moves.push_back(Move(s,to,p,taken,true).code);
            if (table::valid[piece(Defend,p)] & bit(to)) moves.push_back(plain.code);
        }
    }
    for (const auto& x : n.edges) listed.push_back(x.move.code);
    std::sort(moves.begin(),moves.end());
    std::sort(listed.begin(),listed.end());
    return moves==listed;
}

// What the main line, rule C and the counts need, from the finished tree.
// Plies decrease along every edge read here.
void TreeBuilder::read() {
    auto& nodes = tree.nodes;
    std::vector<int> order(nodes.size());
    std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](int a, int b) { return nodes[a].plies<nodes[b].plies; });
    for (int i : order) {
        auto& n = nodes[i];
        if (n.mated()) {
            n.amari = n.board.hand[Attack]!=0;
            n.clean = !n.amari;
            continue;
        }
        const bool all = n.turn==Defend;
        n.amari = all;
        for (const auto& x : n.edges)
            if (n.longest(x) && nodes[x.next].amari!=all) n.amari = !all;
        n.clean = all;
        for (const auto& x : n.edges)
            if (tree.candidate(n,x) && nodes[x.next].clean!=all) n.clean = !all;
    }
    nodes[0].main = true;
    for (auto it=order.rbegin(); it!=order.rend(); ++it) {
        const auto& n = nodes[*it];
        if (!n.main) continue;
        int correct = 0;
        for (const auto& x : n.edges)
            if (tree.candidate(n,x)) { nodes[x.next].main = true; ++correct; }
        if (n.turn==Attack) {
            tree.branching += correct>1;
            tree.widest = std::max(tree.widest,correct);
        }
    }
    for (int at=0; !nodes[at].mated();) {
        const auto& n = nodes[at];
        const Tree::Edge* best = nullptr;
        for (const auto& x : n.edges)
            if (tree.candidate(n,x) && nodes[x.next].clean==n.clean &&
                (!best || line_key(x.move)<line_key(best->move))) best = &x;
        if (!best) throw Stop{"no principal move"};
        tree.line.push_back(best->move);
        at = best->next;
    }
    tree.covered = std::all_of(nodes.begin(),nodes.end(),[&](const Tree::Node& n) {
        return n.turn==Attack || all_replies(n);
    });
}

void TreeBuilder::build(const Board& root, int plies) {
    attack(root,plies,plies);
    read();
    tree.known = true;
}
}  // namespace tsume
