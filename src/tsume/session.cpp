#include "session.hpp"
#include "attempt.hpp"
#include <algorithm>
#include <map>
#include <numeric>
#include <tuple>

namespace tsume {
using namespace search;

namespace {
// Try every question in this many nodes first. A bounded question is
// settled as well by an outright escape or by a mate that already fits.
constexpr int QuickProof = 1<<14;

// How many men of each kind there are, on the board and in both hands.
std::array<int,King> men(const Board& b) {
    std::array<int,King> n{};
    for (int p=Pawn; p<King; ++p) n[p] = number(b.hand[Attack],p)+number(b.hand[Defend],p);
    for (Bits left=b.occupied; left;) {
        const int p = b.at(pop(left));
        if (p!=King) ++n[p>King ? raw(p) : p];
    }
    return n;
}

void set_switches(const Ask& ask) { switches = {ask.rule==RuleF::Tsume,ask.pawn_mate}; }
}  // namespace

struct Session::Proof { Value root = Value::estimate(1,1,0); };

Session::Session(int hash_mib) : hash(hash_mib) {}
Session::~Session() = default;

// A new engine for each question, so that nothing can depend on the
// questions before it. Its tables start small and grow with the search.
bool Session::prepare(const Board& pos, const Ask& ask) {
    Limits limits{ask.nodes,0,nullptr};
    const Rules rules = ask.rule==RuleF::None ? Rules::Legal : Rules::Tsume;
    proof = std::make_unique<Proof>();
    set_switches(ask);
    // The keys leave out the defender's hand, which follows from the rest
    // only while the men in play are the same.
    const auto in_play = men(pos);
    const bool keep = engine && ask.keep && ask.rule==RuleF::None && last==RuleF::None &&
                      last_pawn_mate==switches.pawn_mate && last_men==in_play;
    last_men = in_play;
    last_pawn_mate = switches.pawn_mate;
    if (!keep) {
        engine.reset();
        engine = std::make_unique<Solver::Impl>(hash);
        engine->start(pos,limits,true,rules);
    } else {
        // Solver::Impl::start() without clearing the two tables. The ids
        // of path nodes and the salts of private prefixes stay in use
        // there, so path.next and history.attempts must keep counting.
        auto& e = *engine;
        e.rules = rules;
        e.joint = nullptr;
        e.long_line = false;
        e.defence_at = -1;
        e.supplied_length = 0;
        e.trying_window = e.replaying = e.comparing_blocks = false;
        e.checking_retraces = false;
        e.frame_offset = 0;
        e.direct_window = e.fold_checks = false;
        e.wide_window.reset();
        e.refinement = {};
        e.probe_nodes = 0;
        e.open_kings = pos.king[Attack]!=None && count(pos.occupied)<24;
        e.budget.init(limits);
        e.archive.reset();
        e.checked_escapes.clear();
        e.open_escapes.clear();
        e.tried_escapes.clear();
        e.forced_checks.clear();
        e.lance_bound.positions.clear();
        e.lance_bound.preceding.clear();
        e.path.clear();
        e.history.prior.reset();
        e.history.watch = nullptr;
        e.history.reset();
        e.retraced.clear();
    }
    last = ask.rule;
    return keep;
}

void Session::prove(Board b, Side turn, const Ask& ask, Reply& reply) {
    auto& e = *engine;
    const Reply::Verdict no = ask.maxlen<0 ? Reply::NoMate : Reply::NotWithin;
    auto settle = [&](Value v) {
        if (v.nomate()) { reply.verdict = no; return true; }
        if (!v.mate() || (ask.maxlen>=0 && v.len>ask.maxlen)) return false;
        // Every rule only removes replies from a legal strategy.
        reply.verdict = Reply::Mate;
        proof->root = v;
        return true;
    };
    if (settle(e.raw_value(b,turn))) return;
    e.archive.enabled = !ask.only_verdict;
    e.fold_checks = true;
    // One unit below Inf keeps to the plain search, without the large
    // move-ordering tables of the full passes. Clearing those takes
    // longer than most questions.
    auto v = e.scout(b,turn,0,QuickProof,Inf-1);
    const bool done = settle(v);
    if (!done && ask.maxlen<0) {
        v = e.initial_proof(b,turn);
        if (!settle(v)) throw Stop{"no decision"};
    }
    e.fold_checks = false;
    if (done || ask.maxlen<0) return;
    e.archive.reset();
    reply.verdict = e.root_window(b,turn,score(ask.maxlen)) ? Reply::Mate : Reply::NotWithin;
}

// Play out a strategy which mates by legal moves within limit. Among the
// replies follow one with the weakest proved bound. Its length is only an
// upper bound on the shortest mate.
std::vector<Move> Session::within(Board b, Side turn, int limit) {
    auto& e = *engine;
    std::vector<Move> line;
    for (;; limit-=2) {
        MoveList moves;
        b.generate(turn,moves);
        if (turn==Defend && !moves.size) return line;
        Move next{};
        if (turn==Attack) {
            next = b.mate_one(moves);
            auto wins = [&](Move m) {
                Board child = b;
                child.play(Attack,m);
                return e.can(child,Defend,limit-2,0);
            };
            std::uint16_t witness = 0;
            if (!next && e.can(b,Attack,limit,0,&witness) && witness) {
                next = moves.find(witness);
                if (next && !wins(next)) next = {};
            }
            for (int i=0; !next && i<moves.size; ++i)
                if (wins(moves.moves[i])) next = moves.moves[i];
        } else {
            int worst = -2;
            for (Move m : moves) {
                Board child = b;
                child.play(Defend,m);
                if (!e.can(child,Attack,limit-2,0)) throw Stop{"inconsistent bounded line"};
                const auto key = position_key(child.key,Attack);
                const auto& known = e.bounds.get(key,child.hand[Attack]);
                int high = known.matches(key,child.hand[Attack]) ? known.high : 0;
                if (high<=limit-2 && high>worst) { worst = high; next = m; }
            }
            if (!next) next = moves.moves[0];
        }
        if (!next) throw Stop{"inconsistent bounded line"};
        line.push_back(next);
        b.play(turn,next);
        turn = other(turn);
    }
}

// Check a line move by move, independently of the search.
bool Session::replay(Board b, Side turn, const std::vector<Move>& line, RuleF rule) {
    MoveList moves;
    for (Move m : line) {
        b.generate(turn,moves);
        Move legal = moves.find(m.code);
        if (!legal || legal.before!=m.before || legal.capture!=m.capture) return false;
        b.play(turn,legal);
        turn = other(turn);
    }
    if (turn!=Defend || !b.checkers(Defend)) return false;
    return !b.has_evasion() || (rule!=RuleF::None && engine->can(b,Defend,ending(b),0));
}

void Session::line(const Board& pos, Side turn, const Ask& ask, Reply& reply) {
    auto& e = *engine;
    e.budget.limits.nodes = ask.nodes ? e.budget.stats.nodes+ask.nodes : 0;
    auto accept = [&](std::vector<Move> pv, bool minimal) {
        if (!replay(pos,turn,pv,ask.rule)) throw Stop{"inconsistent line"};
        reply.pv = std::move(pv);
        reply.complete = true;
        reply.minimal = minimal || reply.pv.size()<=1;
        Board b = pos;
        Side side = turn;
        for (Move m : reply.pv) {
            b.play(side,m);
            side = other(side);
        }
        reply.value = score(int(reply.pv.size()),b.hand[Attack]!=0);
    };
    Result raw;
    std::vector<int> upper;
    const Value root = proof->root;
    const bool physical = root.mate();
    if (physical) {
        const bool guide = ask.shortest && root.len>=64;
        reply.line_reason = attempt([&] {
            e.recover(pos,turn,root,raw,guide ? ProofLine::Guide : ProofLine::Longest,
                      ask.shortest ? &upper : nullptr);
            accept(raw.pv,false);
        });
        e.path.clear();
    } else if (ask.rule==RuleF::None) {
        reply.line_reason = attempt([&] { accept(within(pos,turn,score(ask.maxlen)),false); });
    }
    // Under rule F a bounded mate may leave futile blocks on the
    // board. Only an exact score tells them from real replies.
    if (!ask.shortest && (physical || ask.rule==RuleF::None)) return;
    // The search for the shortest mate starts from a whole line.
    if (physical && !reply.complete) return;
    e.archive.enabled = false;
    reply.line_reason = attempt([&] {
        Board b = pos;
        Result best;
        std::vector<Move> verified;
        int value;
        if (!physical) value = e.optimal(b,turn,score(ask.maxlen));
        else {
            // As in Solver::run(): when the first line is long, try short
            // windows before comparing the proof from the leaves.
            if (root.len>=16 && e.short_solution(pos,turn,root.len,best)) {
                accept(best.pv,true);
                return;
            }
            value = e.refine_path(pos,turn,raw,std::move(upper),-2,
                                  Solver::Impl::RefinementLevels,&verified);
        }
        e.exact_line(pos,turn,value,best,verified);
        accept(best.pv,true);
    });
}

// The replies at a defence root whose shortest mate is known. A reply counts
// among the longest if it is effective and holds out for that length.
void Session::sort_replies(const Board& pos, Reply& reply) {
    auto& e = *engine;
    const int value = reply.value;
    e.archive.enabled = false;
    reply.replies.reason = attempt([&] {
        MoveList moves;
        pos.generate(Defend,moves);
        for (Move m : moves) {
            if (e.useless(pos,m,value)) {
                reply.replies.futile.push_back(m);
                continue;
            }
            Board b = pos;
            b.play(Defend,m);
            if (!e.can(b,Attack,value-2,0)) throw Stop{"effective reply is too long"};
            if (!e.can(b,Attack,value-3,0)) reply.replies.longest.push_back(m);
        }
        reply.replies.known = true;
    });
}

// Lengths strictly decrease along the edges, so the nodes in order of their
// length are also in order of dependence.
void Session::walk_region(const Board& pos, const Ask& ask, Reply& reply) {
    auto& e = *engine;
    auto& r = reply.region;
    e.archive.enabled = false;
    e.budget.limits.nodes = ask.nodes ? e.budget.stats.nodes+ask.nodes : 0;
    r.reason = attempt([&] {
        std::map<std::tuple<Key,Key,Hand,int>,int> known;
        std::size_t bytes = 0;
        // Beside the position itself its place in the map, and its line in the answer.
        constexpr std::size_t Each = sizeof(Region::Node)+sizeof(*known.begin())+4*sizeof(void*)+160, Edge = sizeof(Region::Edge)+16;
        auto enter = [&](const Board& b, Side turn, int plies, int value) {
            auto [it,fresh] = known.try_emplace({position_key(b.key,turn),second_key(b),b.hand[Attack],plies},int(r.nodes.size()));
            if (fresh) {
                bytes += Each;
                if (r.nodes.size()>=Region::widest || bytes>Region::largest) throw Stop{"wide region"};
                r.nodes.push_back({b,turn,plies,value,false,false,false,{},{}});
            }
            return it->second;
        };
        enter(pos,Attack,int(reply.pv.size()),reply.value);
        for (int i=0; i<int(r.nodes.size()); ++i) {
            Board b = r.nodes[i].board;
            const Side turn = r.nodes[i].turn;
            const int plies = r.nodes[i].plies, value = r.nodes[i].value;
            for (Move m : e.optimal_moves(b,turn,value)) {
                Board child = r.nodes[i].board;
                child.play(turn,m);
                const int to = enter(child,other(turn),plies-1,value-2);
                r.nodes[i].edges.push_back({m,to});
                bytes += Edge;
            }
            if (plies && r.nodes[i].edges.empty()) throw Stop{"no principal move"};
            if (ask.replies && turn==Defend) {
                MoveList moves;
                b.generate(Defend,moves);
                for (Move m : moves)
                    if (e.useless(r.nodes[i].board,m,value)) {
                        r.nodes[i].futile.push_back(m);
                        bytes += Edge;
                    }
            }
        }
        std::vector<int> order(r.nodes.size());
        std::iota(order.begin(),order.end(),0);
        std::stable_sort(order.begin(),order.end(),[&](int a, int b) { return r.nodes[a].plies<r.nodes[b].plies; });
        auto candidate = [&](const Region::Node& n, const Region::Edge& x) { return r.candidate(n,x); };
        for (int i : order) {
            auto& n = r.nodes[i];
            auto amari = [&](const Region::Edge& x) { return r.nodes[x.to].amari; };
            auto clean = [&](const Region::Edge& x) { return r.nodes[x.to].clean; };
            if (n.edges.empty()) {
                n.amari = n.board.hand[Attack]!=0;
                n.clean = !n.amari;
            } else if (n.turn==Attack) {
                n.amari = std::any_of(n.edges.begin(),n.edges.end(),amari);
                n.clean = std::any_of(n.edges.begin(),n.edges.end(),clean);
            } else {
                n.amari = std::all_of(n.edges.begin(),n.edges.end(),amari);
                n.clean = std::all_of(n.edges.begin(),n.edges.end(),
                                      [&](const Region::Edge& x) { return !candidate(n,x) || clean(x); });
            }
        }
        r.nodes[0].main = true;
        for (auto it=order.rbegin(); it!=order.rend(); ++it) {
            const auto& n = r.nodes[*it];
            if (n.main) for (const auto& x : n.edges)
                if (candidate(n,x)) r.nodes[x.to].main = true;
        }
        for (int at=0; !r.nodes[at].edges.empty();) {
            const auto& n = r.nodes[at];
            const Region::Edge* best = nullptr;
            for (const auto& x : n.edges)
                if (candidate(n,x) && r.nodes[x.to].clean==n.clean &&
                    (!best || line_key(x.move)<line_key(best->move))) best = &x;
            if (!best) throw Stop{"no principal move"};
            r.line.push_back(best->move);
            at = best->to;
        }
        r.known = true;
    });
}

Reply Session::ask(const Board& pos, Side turn, const Ask& ask) {
    Reply reply;
    const KeepSwitches keep;
    set_switches(ask);
    side_used = false;
    if (turn==Defend) {
        if (!pos.checkers(Defend)) {
            reply.verdict = Reply::Error;
            reply.reason = "defence root is not in check";
            return reply;
        }
        if (!pos.has_evasion()) {
            reply.verdict = Reply::Mate;
            reply.complete = reply.minimal = reply.replies.known = true;
            return reply;
        }
    }
    try {
        reply.kept = prepare(pos,ask);
        reply.reason = attempt([&] { prove(pos,turn,ask,reply); });
        if (reply.verdict==Reply::Mate && !ask.only_verdict) line(pos,turn,ask,reply);
        if (ask.region && turn==Attack && reply.minimal) walk_region(pos,ask,reply);
        const auto settled = [&] { return ask.first_flaw && has_flaw(reply); };
        if (ask.any_yozume && reply.region.known) find_yozume(ask,reply);
        if (ask.yozume && reply.region.known) {
            if (settled()) reply.yozume.reason = "flawed";
            else list_yozume(ask,reply);
        }
        if (ask.route && reply.region.known) {
            if (settled()) reply.route.reason = "flawed";
            else find_route(ask,reply);
        }
        if (ask.idle && reply.region.known) {
            if (settled()) reply.idle.reason = "flawed";
            else find_idle(pos,ask,reply);
        }
        if (ask.tree && turn==Attack && reply.minimal) {
            auto& t = reply.tree;
            auto& e = *engine;
            const auto before = e.budget.stats.nodes;
            e.archive.enabled = false;
            e.budget.limits.nodes = ask.nodes ? before+ask.nodes : 0;
            t.reason = attempt([&] { TreeBuilder(e,t).build(pos,int(reply.pv.size())); });
            t.searched = e.budget.stats.nodes-before;
        }
        if (ask.replies && turn==Defend && reply.minimal) sort_replies(pos,reply);
        reply.nodes = engine->budget.stats.nodes;
        // Last, so that nothing above depends on it.
        if (ask.escapes && reply.tree.known) find_escapes(ask,reply);
        // Give everything back, the second engine included.
        for (const auto* why : {&reply.reason,&reply.line_reason,&reply.region.reason,&reply.route.reason,
                                &reply.idle.reason,&reply.tree.reason,&reply.replies.reason,&reply.any.reason,&reply.escapes.reason})
            if (*why=="memory") { engine.reset(); side.reset(); }
    } catch (const std::bad_alloc&) {
        engine.reset();
        side.reset();
        reply = {};
        reply.reason = "memory";
    } catch (Stop stop) {
        reply = {};
        reply.verdict = Reply::Error;
        reply.reason = stop.reason;
        if (engine) reply.nodes = engine->budget.stats.nodes;
        engine.reset();
        side.reset();
    } catch (const std::exception& ex) { // Contradiction, too
        reply = {};
        reply.verdict = Reply::Error;
        reply.reason = ex.what();
        engine.reset();
        side.reset();
    }
    return reply;
}
}  // namespace tsume
