// What becomes of a question when its search fails on purpose: with entries in
// the tables which contradict each other, and with a contradiction or a lack
// of memory or nodes at any moment. Built by build-win.sh or as toki-faults with CMake.
#include <algorithm>
#include <array>
#include <bit>
#include <functional>
#include <span>
#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#define private public // the tables of a session
#include "../../src/engine.hpp"
#include "../../src/pawn_route.hpp"
#include "../../src/tsume/session.hpp"
#undef private
#include <cstdlib>
#include <new>

// From the given request on there is no memory left.
long long memory_in = -1;
void* operator new(std::size_t n) {
    if (memory_in>=0 && memory_in--==0) { memory_in = 0; throw std::bad_alloc(); }
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace tsume {
extern long long fault_in;
extern int fault_kind;
}
using namespace tsume;
using namespace tsume::search;

namespace {
int failures = 0;
void check(bool good, const std::string& what) {
    if (good) return;
    ++failures;
    std::printf("FAIL %s\n",what.c_str());
}

template<class F> bool contradicts(F&& f) {
    try { f(); } catch (const Contradiction&) { return true; }
    return false;
}

// Win and loss for one position, in every place of its bucket and in either order.
void tables(const Board& b) {
    const Key key = position_key(b.key,Attack);
    const Hand h = b.hand[Attack];
    const Value win = Value::win(h,3), loss = Value::lose(h);
    auto fresh = [&] {
        auto e = std::make_unique<Solver::Impl>(1);
        e->start(b,{},true,Rules::Legal);
        return e;
    };
    for (int place=0; place<4; ++place)
        for (bool first : {true,false}) {
            auto e = fresh();
            auto& bucket = e->table.writable(key);
            // An open entry for these hands comes first, others fill the bucket.
            for (int i=0; i<4; ++i)
                bucket.put(i,i==place ? Slot::make(key,first ? win : loss,9) :
                             i==(place+1)%4 ? Slot::make(key,Value::estimate(1,1,h),1) :
                                              Slot::make(key^(Key(i+1)<<40),Value::lose(h),9));
            check(contradicts([&] { e->save(key,first ? loss : win,0,5); }),"save, place "+std::to_string(place));
        }
    for (bool first : {true,false}) {
        auto e = fresh();
        const Value mate = Value::win(0,6), none = Value::lose(0);  // within 5
        auto bound = [&] { e->store_limit(key,h,5,mate,1); };
        check(contradicts([&] {
            if (first) { bound(); e->save(key,loss,0,5); e->at_limit(key,h,Attack,3,1,1); }
            else { e->save(key,loss,0,5); bound(); }
        }),"a mate within the limit, but none at all");
        auto o = fresh();
        check(contradicts([&] {
            o->store_limit(key,h,5,mate,1);
            Value longer = none;                                   // more than 7
            longer.len = 9;
            o->store_limit(key,h,7,longer,1);
        }),"bounds the wrong way round");
        auto w = fresh();
        Value above = Value::lose(0);
        above.len = 8;                                             // more than 5
        check(contradicts([&] { w->save(key,win,0,5); w->store_limit(key,h,5,above,1); }),"a mate in 3, but none within 5");
    }
    // These do agree.
    auto e = fresh();
    check(!contradicts([&] {
        e->save(key,win,0,5);
        e->store_limit(key,h,5,Value::win(0,4),1);
        e->save(key^1,loss,0,5);
    }),"no contradiction");
}

std::string text(const Reply& r) {
    std::string s = std::to_string(r.verdict)+(r.minimal ? "m" : "")+(r.complete ? "c" : "")+std::to_string(r.pv.size());
    s += " any "+std::to_string(r.any.asked)+std::to_string(r.any.state)+" idle "+std::to_string(r.idle.complete)+
         std::to_string(count(r.idle.men))+" route "+std::to_string(r.route.complete)+std::to_string(r.route.length);
    return s;
}
// Does r claim anything that the whole search denies?
// Every wrong check of the tree has its answer, and what the tree calls a mate is one.
bool every_check(const Reply& r) {
    std::size_t n = 0;
    for (int id : r.tree.stored_nodes()) {
        const auto& at = r.tree.nodes[id];
        for (int i=0; at.turn==Attack && i<int(at.edges.size()); ++i) {
            if (at.edges[i].next>=0) continue;
            const auto it = r.escapes.answers.find({id,i});
            if (it==r.escapes.answers.end() || (at.edges[i].mate && it->second.state!=Escapes::Mate)) return false;
            ++n;
        }
    }
    return n==r.escapes.answers.size();
}

bool compatible(const Reply& r, const Reply& whole) {
    if (r.verdict==Reply::Error) return false;
    if (r.verdict!=Reply::Unknown && r.verdict!=whole.verdict) return false;
    if (r.minimal && r.pv.size()!=whole.pv.size()) return false;
    if (r.any.asked && r.any.state!=AnyYozume::Open && r.any.state!=whole.any.state) return false;
    if ((r.idle.men & ~whole.idle.men) || (r.idle.complete && r.idle.men!=whole.idle.men)) return false;
    for (const auto& [at,x] : r.escapes.answers) {
        const auto it = whole.escapes.answers.find(at);
        if (r.escapes.visited==false && x.state==Escapes::Open && x.reason.empty()) return false;
        if (it!=whole.escapes.answers.end() && x.state!=Escapes::Open && it->second.state!=Escapes::Open && x.state!=it->second.state) return false;
    }
    if (r.escapes.asked && !r.escapes.failed && !every_check(r)) return false;
    return !r.route.complete || r.route.length==whole.route.length;
}
}  // namespace

int main(int argc, char** argv) {
    const int rounds = argc>1 ? std::atoi(argv[1]) : 40;
    const char* figures[] = {
        // A second solution, an idle man, the pawn-drop route, no mate, a longer mate.
        "6rkl/4SP1ps/5+NB2/5+R3/9/9/9/9/9 b Gb3g2s3n3l16p 1",
        "8k/6G2/9/9/9/9/9/9/9 b G2r2b2g4s4n4l18p 1",
        "9/9/5pS2/4+S1k2/4+B4/9/7G1/9/8L b P2rb3g2s4n3l16p 1",
        "5kb2/4s1g2/2+R3L2/9/9/9/9/9/9 b Srb3g2s4n3l18p 1",
        "9/9/9/6g2/7k1/6L2/6nnp/2B6/5P3 b RGrb2g4s2n3l16p 1",
    };
    long long seed = 12345, hits = 0;
    for (const char* f : figures) {
        const Board b = Board::parse(f);
        tables(b);
        Ask ask;
        ask.rule = RuleF::Tsume;
        ask.shortest = ask.region = ask.tree = ask.any_yozume = ask.yozume = ask.route = ask.idle = ask.escapes = true;
        ask.nodes = 100'000;
        Ask plain;
        plain.nodes = 100'000;
        plain.keep = true;
        fault_in = 1LL<<60;
        const Reply whole = Session(16).ask(b,Attack,ask);
        const long long saves = (1LL<<60)-fault_in;
        const std::string simple = text(Session(16).ask(b,Attack,plain));
        for (int i=0; i<rounds; ++i) {
            seed = (seed*1103515245+12345)&0x7fffffff;
            const long long at = saves ? seed*(saves/1000+1)%saves : 0;
            Session s(16);
            for (int kind : {0,1,2}) {
                fault_kind = kind;
                fault_in = at;
                const Reply r = s.ask(b,Attack,ask);
                const bool hit = fault_in<0;
                fault_in = -1;
                hits += hit;
                const std::string where = std::string(f)+" at "+std::to_string(at)+": "+text(r)+" for "+text(whole);
                if (!kind && hit) {
                    check(r.verdict==Reply::Error && r.pv.empty() && !r.any.asked,"a contradiction was lost: "+where);
                    check(!s.engine && !s.side,"tables kept after a contradiction: "+where);
                } else check(compatible(r,whole),"after a lack of memory or nodes: "+where);
                // The next question starts afresh and gets its usual answer.
                const Reply next = s.ask(b,Attack,plain);
                check(!next.kept && text(next)==simple,"the next question: "+where+", "+text(next));
            }
        }
    }
    // A region with too many positions. The length stands without it.
    {
        Ask ask;
        ask.rule = RuleF::Tsume;
        ask.shortest = ask.region = ask.any_yozume = true;
        Region::widest = 1;
        const Reply r = Session(16).ask(Board::parse(figures[2]),Attack,ask);
        Region::widest = Region::Widest;
        check(r.minimal && !r.region.known && r.region.reason=="wide region" && !r.any.asked,"a wide region");
    }
    {
        Ask ask;
        ask.rule = RuleF::Tsume;
        ask.shortest = ask.region = true;
        Region::largest = 4000;
        const Reply r = Session(16).ask(Board::parse(figures[2]),Attack,ask);
        Region::largest = Region::MaxBytes;
        check(r.minimal && !r.region.known && r.region.reason=="wide region","a large region");
    }
    // No memory from any moment of the search for escapes on: what was there before it stands.
    for (const char* f : figures) {
        const Board b = Board::parse(f);
        Ask ask;
        ask.rule = RuleF::Tsume;
        ask.shortest = ask.tree = true;
        ask.nodes = 20'000;
        auto count = [&](bool escapes) {
            ask.escapes = escapes;
            Session s(16);
            memory_in = 1LL<<60;
            Reply r = s.ask(b,Attack,ask);
            const long long used = (1LL<<60)-memory_in;
            memory_in = -1;
            return std::pair(std::move(r),used);
        };
        const auto [plain,first] = count(false);
        const auto [whole,last] = count(true);
        if (!whole.escapes.asked) continue;
        check(whole.escapes.visited && every_check(whole),"the escapes");
        for (int i=0; i<2*rounds; ++i) {
            // The first ones, where the list of answers is made, and then all over.
            const long long at = i<rounds ? first+i*3 : first+(last-first)*(i-rounds)/rounds;
            Session s(16);
            memory_in = at;
            const Reply r = s.ask(b,Attack,ask);
            const bool hit = memory_in==0;
            memory_in = -1;
            hits += hit;
            const std::string where = std::string(f)+" without memory from "+std::to_string(at)+" of "+std::to_string(last);
            check(r.verdict==plain.verdict && r.minimal && r.tree.known && r.nodes==plain.nodes && r.tree.nodes.size()==plain.tree.nodes.size(),
                  "the answer before the escapes was lost: "+where);
            check(compatible(r,whole) && (!hit || !r.escapes.visited || at+1>=last),"the escapes: "+where);
        }
        // An allowance for the whole figure.
        for (std::uint64_t most : {std::uint64_t(1),std::uint64_t(500),whole.escapes.searched/2}) {
            Escapes::most = most;
            const Reply r = Session(16).ask(b,Attack,ask);
            Escapes::most = Escapes::MaxTotal;
            check(r.escapes.visited && compatible(r,whole) && r.escapes.searched<=most+most/2+200,"the allowance for all: "+std::string(f)+" "+
                  std::to_string(most)+" "+std::to_string(r.escapes.searched));
        }
    }
    // The search for a line which ends in the pawn drop is cut short.
    {
        const Board b = Board::parse(figures[2]);
        Ask ask;
        ask.rule = RuleF::Tsume;
        ask.shortest = ask.region = ask.route = true;
        const Reply whole = Session(16).ask(b,Attack,ask);
        PawnRoute::widest = 1;
        const Reply cut = Session(16).ask(b,Attack,ask);
        check(whole.route.length && whole.route.ending.empty() && !whole.route.line.empty(),"the route");
        check(cut.route.length==whole.route.length && cut.route.complete && cut.route.ending=="wide line","a route without its line");
    }
    std::printf("%s faults: %lld failures set off\n",failures ? "FAIL" : "ok  ",hits);
    return failures!=0;
}
