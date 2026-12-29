// toki-batch: one JSON question per line, one JSON answer per line, in the
// order of the questions. The fields are those of the tsume-batch mode of
// TSUME's KomoringHeights fork. See README.md in this directory.
#include "json.hpp"
#include "../check_depth.hpp"
#include "attempt.hpp"
#include "session.hpp"
#include <algorithm>
#include <chrono>
#include <exception>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <utility>
#include <charconv>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#elif !defined(TOKI_WASM)
#include <pthread.h>
#endif
#ifndef TOKI_ENGINE_ID
#define TOKI_ENGINE_ID "unknown"
#endif

namespace {
using namespace tsume;
using std::string;
using std::to_string;

struct Refused : std::runtime_error { using std::runtime_error::runtime_error; };

constexpr std::uint64_t MaxAllowance = 1'000'000'000'000; // days. Even millions of these add up within 64 bits

struct Question {
    string id = "null", sfen;
    std::vector<string> moves;
    Ask ask;
    bool multipv = false, list_moves = false;
    // Parts of the rule on futile interpositions. Unset: as rulef says.
    std::optional<bool> recapture, moving, surplus;
    bool show_region = false, screen = false;
    int check_depth = 0; // plies
    bool check_line = false;
    bool need_nodes = false; // refuse a question without a limit

    void set_switches() {
        const bool ours = ask.rule==RuleF::Tsume;
        if (check_line && !check_depth) throw Refused("checkLine needs checkDepth");
        if (check_depth && (multipv || list_moves || screen || ask.maxlen>=0 || ask.region || ask.tree || ask.replies ||
                            ask.yozume || ask.any_yozume || ask.idle || ask.route))
            throw Refused("checkDepth is a question of its own");
        ask.switches.no_recapture = !recapture.value_or(!ours);
        ask.switches.moves_block = moving ? !*moving : ours;
        ask.switches.plain_length = surplus ? !*surplus : ours;
        if (ask.rule==RuleF::None && (recapture || moving || surplus))
            throw Refused("shortRecapture, movingBlocks and surplusTies need rulef toki or tsume");
        if (ask.tree && (!ask.shortest || multipv || ask.rule!=RuleF::Tsume))
            throw Refused("graph needs rulef tsume and post MinLength, without multipv");
        if (ask.rule==RuleF::Tsume && (!ask.switches.moves_block || !ask.switches.plain_length) &&
            (ask.tree || ask.yozume || ask.any_yozume || ask.idle || ask.route || screen))
            throw Refused("movingBlocks and surplusTies are not supported by graph, yozume, hasYozume, inert, screen and ufzRoute");
        if (ask.tree && !ask.switches.no_recapture) throw Refused("shortRecapture is not supported by graph");
        show_region = ask.region;
        if (screen) ask.any_yozume = ask.idle = ask.first_flaw = true;
        if (ask.yozume || ask.any_yozume || ask.idle || ask.route) {
            if (!ask.shortest || multipv || ask.rule!=RuleF::Tsume || ask.switches.pawn_mate)
                throw Refused("yozume, hasYozume, inert, screen and ufzRoute need rulef tsume and post MinLength, without multipv and ufz");
            ask.region = true;
        }
        if (ask.region && (!ask.shortest || multipv)) throw Refused("region needs post MinLength, without multipv");
        if (ask.replies && (!ask.shortest || multipv)) throw Refused("replies needs post MinLength, without multipv");
    }
};

RuleF rule_of(const string& name) {
    if (name=="none" || name=="0") return RuleF::None;
    if (name=="toki") return RuleF::Toki;
    if (name=="tsume") return RuleF::Tsume;
    throw Refused("rulef "+name+" is not supported (\"none\", \"toki\" or \"tsume\")");
}
const char* name(RuleF r) { return r==RuleF::None ? "none" : r==RuleF::Toki ? "toki" : "tsume"; }

// Read every field of a line, or refuse the question. Nothing is ignored.
void parse(const string& text, Question& q) {
    std::map<string,json::Value> fields;
    const bool good = json::Parser(text).object(fields);
    using Type = json::Value::Type;
    // Echo the id of a question refused for any other reason.
    if (auto it = fields.find("id"); it!=fields.end() && it->second.type!=Type::Strings)
        q.id = it->second.dump();
    if (!good) throw Refused("bad json");
    for (const auto& [key,v] : fields) {
        auto bad = [&, &key=key](const char* wanted) { return Refused("bad "+key+" ("+wanted+")"); };
        auto flag = [&, &v=v] {
            if (v.type==Type::Bool) return v.flag;
            throw bad("true or false");
        };
        auto number = [&, &v=v] {
            if (auto n = v.integer()) return *n;
            throw bad("a non-negative integer");
        };
        auto unsupported = [&, &key=key](const string& what) { return Refused(key+" "+what+" is not supported"); };
        if (key=="id") {
            if (v.type==Type::Strings) throw bad("string, number, true, false or null");
        } else if (key=="sfen") {
            if (v.type!=Type::String) throw bad("a string");
            q.sfen = v.text;
        } else if (key=="moves") {
            if (v.type!=Type::Strings) throw bad("an array of strings");
            q.moves = v.items;
        } else if (key=="nodes") {
            q.ask.nodes = number();
            if (q.ask.nodes>MaxAllowance) throw bad("at most 10^12");
        }
        else if (key=="maxlen") {
            auto n = number();
            if (n>=std::uint64_t(MaxPly)) throw bad("below 4096");
            q.ask.maxlen = int(n);
        } else if (key=="rulef") {
            if (v.type!=Type::String && v.type!=Type::Number) throw bad("\"none\", \"toki\" or \"tsume\"");
            q.ask.rule = rule_of(v.text);
        } else if (key=="post") {
            if (v.type!=Type::String) throw bad("\"None\" or \"MinLength\"");
            if (v.text!="None" && v.text!="MinLength") throw unsupported(v.text);
            q.ask.shortest = v.text=="MinLength";
        } else if (key=="multipv") {
            if (v.type!=Type::String || v.text!="all") throw unsupported("other than \"all\"");
            q.multipv = true;
        } else if (key=="listMoves") q.list_moves = flag();
        else if (key=="region") q.ask.region = flag();
        else if (key=="regionMax") {
            const auto n = number();
            if (!n || n>1'000'000) throw bad("from 1 to 1000000");
            q.ask.region_max = std::size_t(n);
        }
        else if (key=="yozume") q.ask.yozume = flag();
        else if (key=="hasYozume") q.ask.any_yozume = flag();
        else if (key=="inert") q.ask.idle = flag();
        else if (key=="ufzRoute") q.ask.route = flag();
        else if (key=="checkDepth") {
            const auto n = number();
            if (!n || n>99) throw bad("from 1 to 99");
            q.check_depth = int(n);
        } else if (key=="checkLine") q.check_line = flag();
        else if (key=="screen") q.screen = flag();
        else if (key=="firstFlaw") q.ask.first_flaw = flag();
        else if (key=="replies") q.ask.replies = flag();
        else if (key=="shortRecapture") q.recapture = flag();
        else if (key=="movingBlocks") q.moving = flag();
        else if (key=="surplusTies") q.surplus = flag();
        else if (key=="keepTable") q.ask.keep = flag();
        else if (key=="graph") {
            q.ask.tree = flag();
        } else if (key=="ufz") {
            if (v.type==Type::Bool) q.ask.switches.pawn_mate = v.flag;
            else if (v.type==Type::String && (v.text=="forbid" || v.text=="allow"))
                q.ask.switches.pawn_mate = v.text=="allow";
            else throw bad("\"forbid\", \"allow\", true or false");
        } else throw Refused("unknown field "+key);
    }
    if (!fields.count("sfen")) throw Refused("no sfen");
    if (q.need_nodes && !q.ask.nodes) throw Refused("nodes is needed here, from 1 to 10^12");
    q.set_switches();
    // The rule for the moves up to the root, too. Session sets its own.
    switches = {};
    switches.pawn_mate = q.ask.switches.pawn_mate;
}

// The engine's attacker is always black. A position whose attacker is
// white is turned by 180 degrees with the colours exchanged.
string turned(const string& sfen) {
    std::istringstream in(sfen);
    string rows, side, hands, rest;
    in >> rows >> side >> hands;
    std::getline(in,rest);
    auto swap_case = [](string s) {
        for (char& c : s) {
            if (c>='a' && c<='z') c = char(c-32);
            else if (c>='A' && c<='Z') c = char(c+32);
        }
        return s;
    };
    string back;
    for (auto i=rows.size(); i--;) {
        const bool promoted = i && rows[i-1]=='+' && rows[i]!='+';
        if (promoted) back += '+';
        back += rows[i];
        i -= promoted;
    }
    return swap_case(back)+(side=="b" ? " w " : side=="w" ? " b " : " "+side+" ")+swap_case(hands)+rest;
}

string turned_move(string usi) {
    for (std::size_t i=0; i<usi.size() && i<4; ++i) {
        char& c = usi[i];
        if (c>='1' && c<='9') c = char('1'+'9'-c);
        else if (c>='a' && c<='i') c = char('a'+'i'-c);
    }
    return usi;
}

// Hands in the order of the USI protocol, black first.
string hand_text(Hand h, bool black) {
    string s;
    for (int p : {Rook,Bishop,Gold,Silver,Knight,Lance,Pawn}) {
        int n = number(h,p);
        if (!n) continue;
        if (n>1) s += to_string(n);
        s += black ? piece_name(p) : char(piece_name(p)+32);
    }
    return s;
}

string sfen_text(const Board& b, Side turn, int ply) {
    string s;
    for (int y=0; y<9; ++y) {
        if (y) s += '/';
        int empty = 0;
        for (int x=8; x>=0; --x) {
            const int c = b.cell[square(x,y)];
            if (!c) { ++empty; continue; }
            if (empty) s += to_string(std::exchange(empty,0));
            const int p = kind(c);
            if (p>King) s += '+';
            s += (c>>4)==Attack ? piece_name(p) : char(piece_name(p)+32);
        }
        if (empty) s += to_string(empty);
    }
    const string hands = hand_text(b.hand[Attack],true)+hand_text(b.hand[Defend],false);
    return s+(turn==Attack ? " b " : " w ")+(hands.empty() ? "-" : hands)+" "+to_string(ply);
}

// turned() leaves white's hand first.
string straight(const string& sfen) {
    std::istringstream in(sfen);
    string rows, side, hands, ply, black, white, digits;
    in >> rows >> side >> hands >> ply;
    for (char c : hands) {
        if (c>='0' && c<='9') { digits += c; continue; }
        (c>='a' ? white : black) += digits+c;
        digits.clear();
    }
    return rows+" "+side+" "+black+white+" "+ply;
}

struct Root {
    Board board;        // the attacker is black here
    Side turn = Attack; // Defend: the position after a check
    bool flipped = false;
    string sfen;        // as asked, after the moves

    string usi(Move m) const { return flipped ? turned_move(m.usi()) : m.usi(); }

    explicit Root(const Question& q) {
        std::istringstream in(q.sfen);
        string rows, side, hands, count;
        if (!(in >> rows >> side >> hands) || (side!="b" && side!="w")) throw Refused("bad sfen");
        // Board::parse needs the king of the second player.
        flipped = rows.find('k')==rows.npos;
        try {
            board = Board::parse(flipped ? turned(q.sfen) : q.sfen);
            turn = (side=="b")!=flipped ? Attack : Defend;
            board.validate(turn,false);
        } catch (const std::invalid_argument& ex) {
            throw Refused(string("bad sfen: ")+ex.what());
        }
        int ply = in >> count ? std::stoi(count) : 1;
        if (ply<0 || ply>1'000'000) throw Refused("bad sfen: move number");
        for (const auto& m : q.moves) {
            try {
                board.play(turn,board.parse_move(turn,flipped ? turned_move(m) : m));
            } catch (const std::invalid_argument&) {
                throw Refused("illegal move "+m);
            }
            turn = other(turn);
            ++ply;
        }
        string text = sfen_text(board,turn,ply);
        sfen = flipped ? turned(text) : text;
        if (flipped) sfen = straight(sfen);
        // Who attacks, as KomoringHeights reads it: the side to move,
        // unless it is in check or there is no king to be mated.
        const Side them = other(turn);
        const bool attacks = board.king[turn]==None ||
                             (board.king[them]!=None && !board.checkers(turn));
        const Side attacker = attacks ? turn : them;
        if (attacker==Defend) {
            board = Board::parse(turned(text));
            turn = other(turn);
            flipped = !flipped;
        }
        board.search_ply = 0;
    }
};

// Everything known about one mate, seen from the root of the question.
struct Ending { string hand; bool pawn_drop = false; };
Ending ending_of(const Root& root, const std::vector<Move>& pv) {
    Board b = root.board;
    Side turn = root.turn;
    for (Move m : pv) { b.play(turn,m); turn = other(turn); }
    auto hand = hand_text(b.hand[Attack],!root.flipped);
    return {hand.empty() ? "-" : hand, !pv.empty() && pv.back().is_drop() && pv.back().before==Pawn};
}

const char* text(bool value) { return value ? "true" : "false"; }

template<class List, class Text>
string array(const List& list, Text&& item) {
    string s = "[";
    for (const auto& x : list) {
        if (s.size()>1) s += ',';
        s += item(x);
    }
    return s+"]";
}

string why(const Reply& r) {
    string s;
    if (r.verdict==Reply::Unknown) s += ",\"reason\":"+json::quote(r.reason);
    if (!r.line_reason.empty()) s += ",\"lineReason\":"+json::quote(r.line_reason);
    if (r.reason=="depth") s += ",\"depthCutoff\":true";
    return s;
}

std::vector<string> sorted_moves(const Root& root) {
    MoveList list;
    root.board.generate(root.turn,list);
    std::vector<string> names;
    for (Move m : list) names.push_back(root.usi(m));
    std::sort(names.begin(),names.end());
    return names;
}

// How many of the 38 men other than kings are nowhere, on the board or in a hand.
int missing(const Board& b) {
    int n = 38;
    for (int i=0; i<81; ++i) n -= b.cell[i] && b.at(i)!=King;
    for (int p=Pawn; p<King; ++p) n -= number(b.hand[Attack],p)+number(b.hand[Defend],p);
    return n;
}

string common(const Question& q, const Root& root) {
    string s = ",\"rootOr\":"+string(text(root.turn==Attack))+",\"rootSfen\":"+json::quote(root.sfen);
    if (q.ask.switches.pawn_mate) s += ",\"ufz\":\"allow\"";
    if (q.ask.rule==RuleF::Toki || q.ask.rule==RuleF::Tsume)
        s += ",\"shortRecapture\":"+string(text(!q.ask.switches.no_recapture))+",\"movingBlocks\":"+
             text(!q.ask.switches.moves_block)+",\"surplusTies\":"+text(!q.ask.switches.plain_length);
    if (q.ask.maxlen>=0) s += ",\"maxlen\":"+to_string(q.ask.maxlen);
    if (const int n = missing(root.board)) s += ",\"menMissing\":"+to_string(n);
    if (q.list_moves) s += ",\"rootMoves\":"+array(sorted_moves(root),json::quote);
    return s;
}

// Squares counted from the top left of the diagram.
int place(int square) { return 9*rank(square)+8-file(square); }

// The `solution` object of TSUME's catalogue: the tree as the game needs it
// (without futile replies, nor longest replies outside the main region) and
// the counts over the whole tree.
string solution_text(const Tree& t) {
    const auto& root = t.nodes[0];
    string nodes;
    std::vector<bool> written(t.nodes.size());
    std::vector<int> todo{0};
    while (!todo.empty()) {
        const int id = todo.back();
        todo.pop_back();
        if (written[id]) continue;
        written[id] = true;
        const auto& n = t.nodes[id];
        const string name = "\"n"+to_string(id)+"\"";
        if (!nodes.empty()) nodes += ',';
        nodes += name+":{\"id\":"+name+",\"side\":"+(n.turn==Attack ? "\"attack\"" : "\"defense\"")+
                 ",\"sfen\":"+json::quote(sfen_text(n.board,n.turn,1))+",\"outcome\":\"MATE\",\"distance\":"+to_string(n.plies)+
                 ",\"moves\":[";
        std::vector<int> children;
        bool first = true;
        for (const auto& x : n.edges) {
            if (x.useless || (n.turn==Defend && n.longest(x) && !t.candidate(n,x))) continue;
            if (!first) nodes += ',';
            first = false;
            nodes += "{\"usi\":\""+x.move.usi()+"\",\"outcome\":"+(x.mate ? "\"MATE\",\"distance\":"+to_string(x.plies) : "\"REFUTED\"");
            if (x.next>=0) {
                nodes += ",\"next\":\"n"+to_string(x.next)+"\"";
                children.push_back(x.next);
            }
            if (x.reply) nodes += ",\"refutation\":\""+x.reply.usi()+"\"";
            nodes += '}';
        }
        nodes += "]}";
        todo.insert(todo.end(),children.rbegin(),children.rend());
    }
    std::uint64_t replies = 0, widest = 0, defences = 0, blocks = 0, useless = 0, drops = 0, promotions = 0, king = 0;
    for (const auto& n : t.nodes) {
        if (n.turn==Defend) {
            ++defences;
            replies += n.edges.size();
            widest = std::max<std::uint64_t>(widest,n.edges.size());
        }
        for (const auto& x : n.edges) {
            drops += x.move.is_drop();
            promotions += x.move.promotes();
            king += x.move.before==King;
            useless += x.useless;
            blocks += n.turn==Defend && x.move.is_drop() && !x.useless;
        }
    }
    Move best{};
    int correct = 0;
    for (const auto& x : root.edges)
        if (root.longest(x)) {
            ++correct;
            if (!best || line_key(x.move)<line_key(best)) best = x.move;
        }
    const int k = root.board.king[Defend];
    int near = 0;
    for (int s=0; s<81; ++s) near += root.board.cell[s] && distance(s,k)<=2;
    const int edge = std::min({file(k),8-file(k),rank(k),8-rank(k)});
    char mean[32];
    const auto end = std::to_chars(mean,mean+sizeof mean,defences ? double(replies)/double(defences) : 0.0).ptr;
    auto field = [](const char* name, std::uint64_t v) { return ",\""+string(name)+"\":"+to_string(v); };
    const string plies = to_string(root.plies);
    return "{\"matePly\":"+plies+",\"uniqueFirstMove\":"+text(correct==1)+",\"firstMove\":\""+best.usi()+
           "\",\"yozumeAllowed\":false"+field("attackerBranchNodes",t.branching)+field("maxAttackerBranching",t.widest)+
           ",\"graph\":{\"root\":\"n0\",\"nodes\":{"+nodes+"}},\"stats\":{\"nodes\":"+to_string(t.searched)+field("cacheHits",t.shared)+
           ",\"budgetExhausted\":false,\"maxPly\":"+plies+",\"exhaustiveWithinBound\":true"+field("nodesNonFutile",t.nodes.size())+
           ",\"nodesKind\":\"toki\"},\"defenseCoverageVerified\":"+text(t.covered)+",\"features\":{\"matePly\":"+plies+
           field("totalSearchNodes",t.searched)+field("solutionTreeNodeCount",t.nodes.size())+field("solutionTreeDepth",root.plies)+
           field("defenderBranchCount",replies)+field("maxDefenderBranching",widest)+",\"meanDefenderBranching\":"+string(mean,end)+
           field("legalCheckingMovesAtRoot",root.edges.size())+field("plausibleWrongChecks",root.edges.size()-correct)+
           ",\"falseMoveDifficulty\":0"+field("numberOfInterpositions",blocks)+field("numberOfUselessInterpositions",useless)+
           ",\"inertPieceCount\":0"+field("numberOfDrops",drops)+",\"numberOfSacrifices\":0"+field("numberOfPromotions",promotions)+
           field("kingMoveCount",king)+field("attackerPieceCount",count(root.board.side[Attack]))+field("boardPieceCount",count(root.board.occupied))+
           field("visualDensityNearKing",near)+field("edgeDistance",edge)+field("transpositionCount",t.shared)+"}}";
}

string single(Session& session, const Question& q, const Root& root) {
    // What an idle man would give to the defender, and whether it matters, takes the whole set.
    if (q.ask.idle) if (const int n = missing(root.board))
        throw Refused("inert and screen need every man in the diagram: "+to_string(n)+" missing, mostly from the defender's hand");
    const Reply r = session.ask(root.board,root.turn,q.ask);
    static constexpr const char* verdicts[] = {"mate","nomate","notWithin","unknown","error"};
    static constexpr const char* states[] = {"proven","disproven","disproven","unknown","unknown"};
    string s = ",\"verdict\":\""+string(verdicts[r.verdict])+"\"";
    if (r.verdict==Reply::Error)
        return s+",\"error\":"+json::quote(r.reason)+",\"nodes\":"+to_string(r.nodes)+common(q,root);
    s += ",\"state\":\""+string(states[r.verdict])+"\",\"nodes\":"+to_string(r.nodes)+common(q,root);
    if (r.verdict==Reply::Mate) {
        if (r.complete) s += ",\"mateLen\":"+to_string(r.pv.size());
        s += ",\"pvComplete\":"+string(text(r.complete));
        s += ",\"pv\":"+array(r.pv,[&](Move m) { return json::quote(root.usi(m)); });
        s += ",\"mateLenMinimal\":"+string(text(r.minimal));
    }
    if (r.replies.known) {
        auto names = [&](const std::vector<Move>& list) {
            std::vector<string> v;
            for (Move m : list) v.push_back(root.usi(m));
            std::sort(v.begin(),v.end());
            return array(v,json::quote);
        };
        s += ",\"futile\":"+names(r.replies.futile)+",\"longest\":"+names(r.replies.longest);
    } else if (q.ask.replies && r.verdict==Reply::Mate && !q.ask.region)
        s += ",\"repliesReason\":"+json::quote(root.turn==Attack ? "attack root" : !r.replies.reason.empty() ? r.replies.reason : "no shortest length");
    // Moves in the main line's order of the attacker seen as black.
    auto edges = [&](const Region::Node& n) {
        return array(n.edges,[&](const Region::Edge& x) {
            return "["+json::quote(root.usi(x.move))+","+to_string(x.to)+"]";
        });
    };
    if (r.region.known) {
        s += ",\"line\":"+array(r.region.line,[&](Move m) { return json::quote(root.usi(m)); });
        // Every mate from the last position of the line, with the attacker's
        // hand after it. A mate that leaves a piece there matters to rule C.
        int at = 0;
        for (std::size_t i=0; i+1<r.region.line.size(); ++i)
            for (const auto& x : r.region.nodes[at].edges)
                if (x.move==r.region.line[i]) { at = x.to; break; }
        s += ",\"finalMates\":"+array(r.region.nodes[at].edges,[&](const Region::Edge& x) {
            const auto hand = hand_text(r.region.nodes[x.to].board.hand[Attack],!root.flipped);
            return "["+json::quote(root.usi(x.move))+","+json::quote(hand.empty() ? "-" : hand)+"]";
        });
        if (q.show_region) s += ",\"region\":"+array(r.region.nodes,[&](const Region::Node& n) {
            string pos = sfen_text(n.board,n.turn,1);
            if (root.flipped) pos = straight(turned(pos));
            pos.resize(pos.rfind(' '));
            string t = "{\"pos\":"+json::quote(pos)+",\"or\":"+text(n.turn==Attack)+",\"plies\":"+to_string(n.plies)+
                       ",\"amari\":"+text(n.amari)+",\"clean\":"+text(n.clean)+",\"main\":"+text(n.main)+",\"moves\":"+edges(n);
            if (n.edges.empty()) {
                const auto hand = hand_text(n.board.hand[Attack],!root.flipped);
                t += ",\"hand\":"+json::quote(hand.empty() ? "-" : hand);
            }
            if (q.ask.replies && n.turn==Defend)
                t += ",\"futile\":"+array(n.futile,[&](Move m) { return json::quote(root.usi(m)); });
            return t+"}";
        });
    } else if (q.ask.region && r.verdict==Reply::Mate)
        s += ",\"regionReason\":"+json::quote(root.turn==Defend ? "defence root" : !r.region.reason.empty() ? r.region.reason : "no shortest length");
    const auto position = [&](const Region::Node& n) {
        string pos = sfen_text(n.board,n.turn,1);
        if (root.flipped) pos = straight(turned(pos));
        pos.resize(pos.rfind(' '));
        return json::quote(pos);
    };
    auto names = [&](const std::vector<Move>& list) {
        std::vector<string> v;
        for (Move m : list) v.push_back(root.usi(m));
        std::sort(v.begin(),v.end());
        return array(v,json::quote);
    };
    if (q.screen && r.verdict==Reply::Mate) {
        const auto flaw = r.region.known ? Session::first_flaw(r) : "open";
        s += ",\"flaw\":"+(flaw.empty() ? "null" : json::quote(flaw));
    }
    if (q.ask.any_yozume && r.any.asked) {
        const auto& any = r.any;
        auto item = [&](const AnyYozume::Item& x, const char* why) {
            const auto& n = r.region.nodes[x.region];
            return "{\"pos\":"+position(n)+",\"plies\":"+to_string(n.plies)+",\"moves\":"+names(x.moves)+
                   ",\"why\":"+json::quote(why)+"}";
        };
        s += ",\"hasYozume\":"+json::quote(any.state==AnyYozume::Yes ? "yes" : any.state==AnyYozume::No ? "no" : "open");
        if (any.state==AnyYozume::Yes) s += ",\"yozumeWitness\":"+item(any.witness,any.witness.longer ? "longer" : "sameLength");
        if (any.state==AnyYozume::Open)
            s += ",\"yozumeOpen\":"+array(any.unknown,[&](auto& x) { return item(x,"nodes"); })+
                 ",\"yozumeDrops\":"+array(any.drops,[&](auto& x) { return item(x,"distantDrop"); });
        s += ",\"hasYozumeNodes\":"+to_string(any.searched)+",\"hasYozumeQuestions\":"+to_string(any.questions);
    } else if (q.ask.any_yozume && r.verdict==Reply::Mate)
        s += ",\"hasYozumeReason\":"+json::quote(r.any.reason.empty() ? "no region" : r.any.reason);
    if (q.ask.yozume && r.yozume.asked) {
        s += ",\"yozumeVisited\":"+string(text(r.yozume.visited))+",\"yozumeComplete\":"+text(r.yozume.complete)+",\"yozumeNodes\":"+to_string(r.yozume.searched);
        s += ",\"yozume\":"+array(r.yozume.nodes,[&](const Yozume::Node& at) {
            const auto& n = r.region.nodes[at.region];
            auto mates = at.mates;
            std::sort(mates.begin(),mates.end(),[&](auto& a, auto& b) { return root.usi(a.move)<root.usi(b.move); });
            string t = "{\"pos\":"+position(n)+",\"plies\":"+to_string(n.plies)+",\"checks\":"+to_string(at.checks);
            t += ",\"mates\":"+array(mates,[&](const Yozume::Mate& m) {
                string u = "{\"move\":"+json::quote(root.usi(m.move));
                if (!m.pv.empty()) u += ",\"mateLen\":"+to_string(m.pv.size())+
                    ",\"pv\":"+array(m.pv,[&](Move x) { return json::quote(root.usi(x)); });
                return u+"}";
            });
            t += ",\"unknown\":"+names(at.unknown);
            if (!at.pawn.empty()) t += ",\"illegalPawnMates\":"+names(at.pawn);
            return t+"}";
        });
    } else if (q.ask.yozume && r.verdict==Reply::Mate)
        s += ",\"yozumeReason\":"+json::quote(r.yozume.reason.empty() ? "no region" : r.yozume.reason);
    if (q.ask.route && r.route.asked) {
        const auto& t = r.route;
        auto ends_in_pawn = [](const std::vector<Move>& v) { return v.back().is_drop() && v.back().before==Pawn; };
        auto line = [&](const std::vector<Move>& v) { return array(v,[&](Move m) { return json::quote(root.usi(m)); }); };
        const int plies = int(r.pv.size());
        s += ",\"ufzRoute\":{\"has\":"+string(t.length ? "true" : t.complete ? "false" : "null")+
             ",\"complete\":"+text(t.complete)+",\"route\":";
        if (!t.length) s += "null";
        else {
            s += "{\"length\":"+to_string(t.length)+",\"gap\":"+to_string(plies-t.length)+",\"ply\":"+to_string(t.ply)+
                 ",\"move\":"+json::quote(root.usi(t.move))+",\"mainMove\":"+json::quote(root.usi(t.main))+
                 ",\"kind\":\""+(t.direct ? "dakai" : "kaihi")+"\",\"relaxedLen\":"+to_string(t.length-t.ply+1)+
                 ",\"pv\":"+(t.line.empty() ? "null" : line(t.line))+",\"endsPawnDrop\":"+
                 // "false" says that no such line exists, not only that this is none.
                 (t.line.empty() || (!t.ending.empty() && !ends_in_pawn(t.line)) ? "null,\"endsPawnDropReason\":"+json::quote(t.ending) :
                  text(ends_in_pawn(t.line)))+",\"pos\":"+position(r.region.nodes[t.region]);
            if (!t.on_line) s += ",\"path\":"+line(t.path);
            s += "}";
        }
        s += "},\"ufzRouteNodes\":"+to_string(t.searched);
    } else if (q.ask.route && r.verdict==Reply::Mate) s += ",\"ufzRouteReason\":"+json::quote(r.route.reason.empty() ? "no region" : r.route.reason);
    if (q.ask.idle && r.idle.asked) {
        auto men = [&](Bits squares) {
            // The attacker's men first, each side by rank from the top and
            // by file from the left, as the diagram is given.
            struct Man { bool other; int at; string text; };
            std::vector<Man> list;
            for (Bits left=squares; left;) {
                const int s = pop(left), p = root.board.at(s);
                const bool own = (root.board.side[Attack] & bit(s)) != 0;
                const string where = square_name(s);
                const string name = string(own!=root.flipped ? "b" : "w")+(p>King ? "+" : "")+char(piece_name(p)&~32);
                list.push_back({!own,root.flipped ? 80-place(s) : place(s),
                    "{\"square\":"+json::quote(root.flipped ? turned_move(where) : where)+",\"piece\":"+json::quote(name)+"}"});
            }
            std::sort(list.begin(),list.end(),[](auto& a, auto& b) { return std::pair(a.other,a.at)<std::pair(b.other,b.at); });
            return array(list,[](const Man& m) { return m.text; });
        };
        s += ",\"inert\":"+men(r.idle.men)+",\"inertUndecided\":"+men(r.idle.open)+
             ",\"inertVisited\":"+text(r.idle.visited)+",\"inertComplete\":"+text(r.idle.complete)+",\"inertNodes\":"+to_string(r.idle.searched);
        if (!r.idle.reason.empty()) s += ",\"inertReason\":"+json::quote(r.idle.reason);
    } else if (q.ask.idle && r.verdict==Reply::Mate)
        s += ",\"inertReason\":"+json::quote(r.idle.reason.empty() ? "no region" : r.idle.reason);
    if (q.ask.tree) {
        // The names of TSUME's fork of KomoringHeights.
        const auto& t = r.tree;
        const string why = root.turn==Defend ? "defenceRoot" : root.flipped ? "whiteAttacks" :
            r.verdict==Reply::NoMate || r.verdict==Reply::NotWithin ? "noMate" : !r.minimal ? "noLength" :
            t.reason=="nodes" ? "budget" : t.reason=="node cap" ? "nodeCap" : !t.reason.empty() ? t.reason :
            r.region.known && r.region.line!=t.line ? "mainLineMismatch" : "";
        s += ",\"graphNodes\":"+to_string(t.searched);
        if (!why.empty()) s += ",\"graphError\":"+json::quote(why);
        else {
            if (!r.region.known) s += ",\"line\":"+array(t.line,[&](Move m) { return json::quote(m.usi()); });
            s += ",\"graphSize\":"+to_string(t.nodes.size())+",\"solution\":"+solution_text(t);
        }
    }
    if (q.recapture) s += ",\"recaptures\":"+to_string(switches.recaptures);
    s += why(r);
    if (q.ask.keep) s += ",\"tableKept\":"+string(text(r.kept));
    return s;
}

// How long the attacker can go on checking, and with checkLine such a line.
string run_of_checks(Session& session, const Question& q, const Root& root) {
    if (root.turn!=Attack) throw Refused("checkDepth needs the attacker to move at the root");
    const KeepSwitches keep_switches;
    switches = {};
    switches.pawn_mate = q.ask.switches.pawn_mate;
    CheckDepth search;
    const int cap = (q.check_depth+1)/2;
    const auto r = search.solve(root.board,cap,q.ask.nodes);
    string s = ",\"verdict\":\"checkDepth\""+common(q,root)+",\"plyCap\":"+to_string(q.check_depth)+
        ",\"checks\":"+to_string(r.checks)+",\"checkPly\":"+to_string(r.checks ? 2*r.checks-1 : 0)+
        ",\"exact\":"+text(r.exact)+",\"capped\":"+text(r.capped)+",\"budgetOut\":"+text(r.stopped)+
        ",\"mate\":"+(r.mate ? text(*r.mate) : "null")+",\"nodes\":"+to_string(r.nodes)+",\"table\":"+to_string(search.table_size());
    if (!q.check_line) return s;
    if (!r.exact) return s+",\"nomateLine\":null,\"nomateLineReason\":\""+(r.capped ? "capped" : "nodes")+"\"";
    bool keep = false;
    std::uint64_t nodes = 0;
    const auto line = search.line(root.board,r.checks,q.ask.nodes,[&](Move m) { return root.usi(m); },
        [&](const Board& b) -> std::optional<bool> {
            Ask ask;
            ask.nodes = q.ask.nodes;
            ask.switches.pawn_mate = q.ask.switches.pawn_mate;
            ask.keep = std::exchange(keep,true);
            ask.only_verdict = true;
            const Reply a = session.ask(b,Attack,ask);
            nodes += a.nodes;
            if (a.verdict==Reply::Error) throw Refused(a.reason);
            if (a.verdict==Reply::Mate) return false;
            if (a.verdict==Reply::NoMate) return true;
            return std::nullopt;
        });
    if (!line) return s+",\"nomateLine\":null,\"nomateLineReason\":\""+(search.stopped ? "nodes" : "no line")+"\"";
    const int plies = int(line->moves.size());
    s += ",\"nomateLine\":{\"line\":"+array(line->moves,[&](Move m) { return json::quote(root.usi(m)); })+
         ",\"plies\":"+to_string(plies)+",\"checks\":"+to_string(r.checks)+
         ",\"end\":\""+(line->repeats ? "repetition" : r.checks ? "k" : "noCheck")+"\",\"repetitionCut\":"+text(line->repeats)+
         ",\"repetitionPly\":"+(line->repeats ? to_string(plies) : "null")+
         ",\"repetitionMove\":"+(line->repeats ? json::quote(root.usi(line->moves.back())) : "null")+
         ",\"replyStatus\":\""+string(plies/2-int(line->repeats),'n')+(line->repeats ? "r" : "")+
         "\",\"backtracks\":"+to_string(line->back)+",\"nodes\":"+to_string(line->nodes+nodes)+"}";
    return s;
}

// Every check of the root as a question of its own on the position after
// it, in the byte order of the USI text.
string listing(Session& session, const Question& q, const Root& root) {
    if (root.turn!=Attack) throw Refused("multipv needs the attacker to move at the root");
    if (q.ask.maxlen==0) throw Refused("maxlen with multipv counts the check: at least 1");
    MoveList list;
    root.board.generate(Attack,list);
    std::vector<std::pair<string,Move>> checks;
    for (Move m : list) checks.emplace_back(root.usi(m),m);
    std::sort(checks.begin(),checks.end(),[](auto& a, auto& b) { return a.first<b.first; });
    Ask ask = q.ask;
    if (ask.maxlen>0) --ask.maxlen;
    std::uint64_t nodes = 0;
    struct Entry { string move; Move code; Reply reply; };
    std::vector<Entry> mates, refuted, unknown, errors;
    for (auto& [usi,m] : checks) {
        Board child = root.board;
        child.play(Attack,m);
        child.search_ply = 0;
        auto r = session.ask(child,Defend,ask);
        nodes += r.nodes;
        auto& to = r.verdict==Reply::Mate ? mates : r.verdict==Reply::Unknown ? unknown :
                   r.verdict==Reply::Error ? errors : refuted;
        to.push_back({usi,m,std::move(r)});
    }
    const bool bounded = q.ask.maxlen>0;
    string s = ",\"verdict\":\"";
    s += !mates.empty() ? "mate" : !unknown.empty() || !errors.empty() ? "unknown" :
         bounded ? "notWithin" : "nomate";
    s += "\",\"multipv\":\"all\""+common(q,root)+",\"checks\":"+to_string(checks.size())+
         ",\"stop\":\"all\",\"nodes\":"+to_string(nodes);
    s += ",\"mates\":"+array(mates,[&](const Entry& e) {
        const auto& r = e.reply;
        std::vector<Move> pv{e.code};
        pv.insert(pv.end(),r.pv.begin(),r.pv.end());
        string t = "{\"move\":"+json::quote(e.move);
        if (r.complete) t += ",\"mateLen\":"+to_string(pv.size());
        t += ",\"lenMinimal\":"+string(text(r.minimal))+",\"pvComplete\":"+text(r.complete);
        t += ",\"pv\":"+array(pv,[&](Move m) { return json::quote(root.usi(m)); });
        if (r.complete) {
            const auto end = ending_of(root,pv);
            t += ",\"hand\":"+json::quote(end.hand)+",\"komaAmari\":"+text(end.hand!="-")+
                 ",\"endsPawnDrop\":"+text(end.pawn_drop);
        }
        const string twin = e.move.back()=='+' ? e.move.substr(0,e.move.size()-1) : e.move+"+";
        for (const auto& x : mates)
            if (x.move==twin) t += ",\"twin\":"+json::quote(twin);
        return t+",\"nodes\":"+to_string(r.nodes)+why(r)+"}";
    });
    auto brief = [&](const Entry& e) {
        return "{\"move\":"+json::quote(e.move)+",\"nodes\":"+to_string(e.reply.nodes)+why(e.reply)+"}";
    };
    s += ",\"refuted\":"+(bounded ? "[]" : array(refuted,brief));
    if (bounded) s += ",\"notWithin\":"+array(refuted,brief);
    s += ",\"unknown\":"+array(unknown,brief)+",\"unsearched\":[]";
    s += ",\"errors\":"+array(errors,[&](const Entry& e) {
        return "{\"move\":"+json::quote(e.move)+",\"error\":"+json::quote(e.reply.reason)+"}";
    });
    return s;
}

struct Settings {
    int hash = 256;
    Question defaults;
    string in, out;
};

// "toki-batch hash=.. nodes=.." as separate words, or, as a USI engine is
// started for one command, "tsume-batch hash=.." "," "quit".
Settings settings(int argc, char** argv) {
    Settings s;
    string all;
    for (int i=1; i<argc && string(argv[i])!=","; ++i) all += string(argv[i])+" ";
    std::istringstream in(all);
    string word;
    for (bool first=true; in >> word; first=false) {
        if (first && (word=="toki-batch" || word=="tsume-batch")) continue;
        const auto eq = word.find('=');
        const auto key = word.substr(0,eq), value = eq==word.npos ? "" : word.substr(eq+1);
        auto number = [&](std::uint64_t low, std::uint64_t high) {
            auto n = json::Value{json::Value::Number,false,value,{}}.integer();
            if (!n || *n<low || *n>high) throw Refused("bad argument "+word);
            return *n;
        };
        if (key=="hash") s.hash = int(number(1,MaxHashMiB));
        else if (key=="nodes") s.defaults.ask.nodes = number(0,MaxAllowance);
        else if (key=="rulef") s.defaults.ask.rule = rule_of(value);
        else if (key=="threads") number(1,1);
        else if (key=="in" && !value.empty()) s.in = value;
        else if (key=="out" && !value.empty()) s.out = value;
        else throw Refused("bad argument "+word);
    }
    return s;
}

// One question as a line of JSON, and its answer.
string answer(Session& session, const string& line, Question q) {
    const auto start = std::chrono::steady_clock::now();
    string body;
    // One bad question must not cost the answers to the others.
    try {
        parse(line,q);
        const Root root(q);
        body = q.check_depth ? run_of_checks(session,q,root) :
               q.multipv ? listing(session,q,root) : single(session,q,root);
    } catch (const std::exception& ex) {
        body = ",\"verdict\":\"error\",\"error\":"+json::quote(ex.what());
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now()-start).count();
    return "{\"id\":"+q.id+body+",\"engine\":\"toki\",\"engineId\":"+json::quote(TOKI_ENGINE_ID)+
           ",\"ruleF\":\""+name(q.ask.rule)+"\",\"ms\":"+to_string(ms)+"}";
}

int run(const Settings& s) {
    std::ifstream file;
    std::ofstream target;
    if (!s.in.empty() && (file.open(s.in,std::ios::binary), !file)) throw Refused("cannot open "+s.in);
    if (!s.out.empty() && (target.open(s.out,std::ios::binary), !target)) throw Refused("cannot open "+s.out);
    std::istream& in = s.in.empty() ? std::cin : file;
    std::ostream& out = s.out.empty() ? std::cout : target;
    Session session(s.hash);
    string line;
    while (std::getline(in,line)) {
        if (!line.empty() && line.back()=='\r') line.pop_back();
        if (line=="end") break;
        if (line.find_first_not_of(" \t")==line.npos) continue;
        out << answer(session,line,s.defaults) << '\n' << std::flush;
        if (!out) return 1;
    }
    return 0;
}

int guarded(const Settings& s) {
    try {
        return run(s);
    } catch (const std::exception& ex) {
        std::cerr << "error: " << ex.what() << '\n';
        return 2;
    }
}
}  // namespace

#ifndef TOKI_WASM // wasm.cpp has an entry of its own
int main(int argc, char** argv) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Settings s;
    try {
        s = settings(argc,argv);
    } catch (const std::exception& ex) {
        std::cerr << "error: " << ex.what() << '\n';
        return 2;
    }
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
    // The linker reserves 32 MiB of stack for the main thread.
    return guarded(s);
#else
    // As in usi.cpp: the default stack may be too small for long mates.
    struct Job { const Settings& s; int code; } job{s,2};
    pthread_t thread;
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) || pthread_attr_setstacksize(&attr,32u*1024*1024) ||
        pthread_create(&thread,&attr,[](void* p) -> void* {
            auto& job = *static_cast<Job*>(p);
            job.code = guarded(job.s);
            return nullptr;
        },&job)) {
        std::cerr << "error: no search thread\n";
        return 2;
    }
    pthread_join(thread,nullptr);
    return job.code;
#endif
}
#endif
