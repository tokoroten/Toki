#include "session.hpp"
#include "../engine.hpp"

namespace tsume {
using namespace search;

namespace {
// Try every question in this many nodes first. A bounded question is
// settled as well by an outright escape or by a mate that already fits.
constexpr int QuickProof = 1<<14;

// The reasons for which the engine may give up without a contradiction.
bool resource(std::string_view reason) {
    for (std::string_view r : {"nodes","depth","proof size","proof memory","wide tree"})
        if (reason==r) return true;
    return false;
}

// Run one stage. A lack of resources is the stage's answer. A
// contradiction inside the engine passes on to Session::ask.
template<class Stage>
std::string attempt(Stage&& stage) {
    try {
        stage();
        return {};
    } catch (Stop stop) {
        if (!resource(stop.reason)) throw;
        return stop.reason;
    } catch (const std::bad_alloc&) {
        return "memory";
    }
}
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
    const bool keep = engine && ask.keep && ask.rule==RuleF::None && last==RuleF::None;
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
    e.archive.enabled = true;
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
    return !b.has_evasion() || (rule==RuleF::Toki && engine->can(b,Defend,ending(b),0));
}

void Session::line(const Board& pos, Side turn, const Ask& ask, Reply& reply) {
    auto& e = *engine;
    e.budget.limits.nodes = ask.nodes ? e.budget.stats.nodes+ask.nodes : 0;
    auto accept = [&](std::vector<Move> pv, bool minimal) {
        if (!replay(pos,turn,pv,ask.rule)) throw Stop{"inconsistent line"};
        reply.pv = std::move(pv);
        reply.complete = true;
        reply.minimal = minimal || reply.pv.size()<=1;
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
    // Under Toki's rule a bounded mate may leave futile blocks on the
    // board. Only an exact score tells them from real replies.
    if (!ask.shortest && (physical || ask.rule==RuleF::None)) return;
    e.archive.enabled = false;
    reply.line_reason = attempt([&] {
        Board b = pos;
        Result best;
        std::vector<Move> verified;
        int value;
        if (!physical) value = e.optimal(b,turn,score(ask.maxlen));
        else {
            if (raw.pv.empty() && turn==Attack) throw Stop{"proof size"};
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

Reply Session::ask(const Board& pos, Side turn, const Ask& ask) {
    Reply reply;
    if (turn==Defend) {
        if (!pos.checkers(Defend)) {
            reply.verdict = Reply::Error;
            reply.reason = "defence root is not in check";
            return reply;
        }
        if (!pos.has_evasion()) {
            reply.verdict = Reply::Mate;
            reply.complete = reply.minimal = true;
            return reply;
        }
    }
    try {
        reply.kept = prepare(pos,ask);
        reply.reason = attempt([&] { prove(pos,turn,ask,reply); });
        if (reply.verdict==Reply::Mate) line(pos,turn,ask,reply);
        reply.nodes = engine->budget.stats.nodes;
        if (reply.reason=="memory" || reply.line_reason=="memory") engine.reset();
    } catch (const std::bad_alloc&) {
        engine.reset();
        reply = {};
        reply.reason = "memory";
    } catch (Stop stop) {
        reply = {};
        reply.verdict = Reply::Error;
        reply.reason = stop.reason;
        if (engine) reply.nodes = engine->budget.stats.nodes;
        engine.reset();
    } catch (const std::exception& ex) {
        reply = {};
        reply.verdict = Reply::Error;
        reply.reason = ex.what();
        engine.reset();
    }
    return reply;
}
}  // namespace tsume
