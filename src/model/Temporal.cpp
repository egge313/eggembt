#include "model/Temporal.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

namespace pn {

const char *toString(TemporalStatus status)
{
    switch (status) {
    case TemporalStatus::Pending:    return "pending";
    case TemporalStatus::Satisfied:  return "satisfied";
    case TemporalStatus::Violated:   return "violated";
    case TemporalStatus::Unfinished: return "unfinished";
    }
    return "pending";
}

bool parseTemporalStatus(const std::string &text, TemporalStatus &out)
{
    for (TemporalStatus s : {TemporalStatus::Pending, TemporalStatus::Satisfied,
                             TemporalStatus::Violated, TemporalStatus::Unfinished}) {
        if (text == toString(s)) {
            out = s;
            return true;
        }
    }
    return false;
}

namespace {

// The parser is deliberately small: a hand-written lexer and a recursive
// descent over the precedence levels. The canonical printer is the inverse;
// the two together are what the loader's round-trip test checks.
enum class TokenType {
    Ident,
    LParen,
    RParen,
    Arrow,
    Ge,
    AndAnd,
    OrOr,
    Bang,
    End
};

struct Token {
    TokenType type = TokenType::End;
    std::string text;
    std::size_t pos = 0;
};

bool identChar(unsigned char c)
{
    return std::isalnum(c) != 0 || c == '_' || c == '.' || c == ':' || c == '/' || c == '-';
}

bool lex(const std::string &text, std::vector<Token> &out, std::string &error)
{
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (std::isspace(c)) {
            ++i;
            continue;
        }
        const std::size_t start = i;
        switch (text[i]) {
        case '(':
            out.push_back({TokenType::LParen, "(", i++});
            continue;
        case ')':
            out.push_back({TokenType::RParen, ")", i++});
            continue;
        case '!':
            out.push_back({TokenType::Bang, "!", i++});
            continue;
        case '&':
            if (i + 1 < text.size() && text[i + 1] == '&') {
                out.push_back({TokenType::AndAnd, "&&", i});
                i += 2;
                continue;
            }
            error = "expected && at offset " + std::to_string(i);
            return false;
        case '|':
            if (i + 1 < text.size() && text[i + 1] == '|') {
                out.push_back({TokenType::OrOr, "||", i});
                i += 2;
                continue;
            }
            error = "expected || at offset " + std::to_string(i);
            return false;
        case '>':
            if (i + 1 < text.size() && text[i + 1] == '=') {
                out.push_back({TokenType::Ge, ">=", i});
                i += 2;
                continue;
            }
            error = "expected >= at offset " + std::to_string(i);
            return false;
        case '-':
            if (i + 1 < text.size() && text[i + 1] == '>') {
                out.push_back({TokenType::Arrow, "->", i});
                i += 2;
                continue;
            }
            break;  // a '-' inside a place id
        default:
            break;
        }
        if (!identChar(c)) {
            error = "unexpected character at offset " + std::to_string(i);
            return false;
        }
        while (i < text.size() && identChar(static_cast<unsigned char>(text[i]))) {
            if (text[i] == '-' && i + 1 < text.size() && text[i + 1] == '>')
                break;
            ++i;
        }
        out.push_back({TokenType::Ident, text.substr(start, i - start), start});
    }
    out.push_back({TokenType::End, std::string(), text.size()});
    return true;
}

int precedence(TemporalOp op)
{
    switch (op) {
    case TemporalOp::Implies:    return 1;
    case TemporalOp::Or:         return 2;
    case TemporalOp::And:        return 3;
    case TemporalOp::Until:      return 4;
    case TemporalOp::Not:
    case TemporalOp::Always:
    case TemporalOp::Eventually:
    case TemporalOp::Next:       return 5;
    case TemporalOp::Atom:       return 6;
    }
    return 0;
}

bool rightAssociative(TemporalOp op)
{
    return op == TemporalOp::Implies || op == TemporalOp::Until || op == TemporalOp::Not
           || op == TemporalOp::Always || op == TemporalOp::Eventually || op == TemporalOp::Next;
}

bool hasPlace(const Net &net, const char *id)
{
    return net.findPlace(id).has_value();
}

// The printer must survive a model whose place ids collide with operator
// words: a real place id wins in the parser, so an operator that could be
// read as a place takes its other spelling (symbol or long word). The
// accepted spellings cover every collision except a model declaring both
// aliases of one operator as places; then the operator keeps its first word.
const char *operatorWord(const Net &net, TemporalOp op)
{
    switch (op) {
    case TemporalOp::Not:
        return hasPlace(net, "NOT") ? "!" : "NOT";
    case TemporalOp::And:
        return hasPlace(net, "AND") ? "&&" : "AND";
    case TemporalOp::Or:
        return hasPlace(net, "OR") ? "||" : "OR";
    case TemporalOp::Implies:
        return hasPlace(net, "IMPLIES") ? "->" : "IMPLIES";
    case TemporalOp::Always:
        return !hasPlace(net, "G") ? "G" : (hasPlace(net, "ALWAYS") ? "G" : "ALWAYS");
    case TemporalOp::Eventually:
        return !hasPlace(net, "F") ? "F" : (hasPlace(net, "EVENTUALLY") ? "F" : "EVENTUALLY");
    case TemporalOp::Next:
        return !hasPlace(net, "X") ? "X" : (hasPlace(net, "NEXT") ? "X" : "NEXT");
    case TemporalOp::Until:
        return !hasPlace(net, "U") ? "U" : (hasPlace(net, "UNTIL") ? "U" : "UNTIL");
    case TemporalOp::Atom:
        return "";
    }
    return "";
}

void printNode(const Net &net, const TemporalFormula &formula, std::uint32_t index,
               int parentPrec, bool parentRightAssoc, bool rightChild, std::string &out)
{
    const TemporalNode &n = formula.nodes[index];
    const int ownPrec = precedence(n.op);
    bool paren = ownPrec < parentPrec;
    if (!paren && ownPrec == parentPrec && parentPrec != 0) {
        if (parentRightAssoc)
            paren = !rightChild;
        else
            paren = rightChild;
    }
    if (paren)
        out += '(';

    switch (n.op) {
    case TemporalOp::Atom:
        out += net.places[n.place].id;
        if (n.threshold != 1)
            out += " >= " + std::to_string(n.threshold);
        break;
    case TemporalOp::Not:
    case TemporalOp::Always:
    case TemporalOp::Eventually:
    case TemporalOp::Next:
        out += operatorWord(net, n.op);
        out += " ";
        printNode(net, formula, n.left, ownPrec, true, true, out);
        break;
    case TemporalOp::And:
    case TemporalOp::Or:
    case TemporalOp::Implies:
    case TemporalOp::Until:
        printNode(net, formula, n.left, ownPrec, rightAssociative(n.op), false, out);
        out += " ";
        out += operatorWord(net, n.op);
        out += " ";
        printNode(net, formula, n.right, ownPrec, rightAssociative(n.op), true, out);
        break;
    }
    if (paren)
        out += ')';
}

class Parser {
public:
    Parser(const Net &net, std::vector<Token> tokens, TemporalFormula &out,
           std::string &canonical, std::string &error)
        : net_(net), tokens_(std::move(tokens)), formula_(out), canonical_(canonical), error_(error)
    {
    }

    bool run()
    {
        const std::uint32_t root = parseImplies();
        if (!ok_)
            return false;
        if (peek().type != TokenType::End) {
            fail("unexpected \"" + peek().text + "\"");
            return false;
        }
        formula_.root = root;
        canonical_.clear();
        printFormula(root, canonical_);
        return true;
    }

private:
    const Token &peek() const { return tokens_[pos_]; }
    const Token &take() { return tokens_[pos_++]; }
    bool check(TokenType type) const { return peek().type == type; }
    bool checkWord(const char *word) const
    {
        return peek().type == TokenType::Ident && peek().text == word;
    }
    bool isPlace(const std::string &id) const { return net_.findPlace(id).has_value(); }

    void fail(const std::string &message)
    {
        if (ok_)
            error_ = message + " at offset " + std::to_string(peek().pos);
        ok_ = false;
    }

    std::uint32_t add(TemporalOp op)
    {
        if (formula_.nodes.size() >= 2048) {
            fail("formula has too many nodes");
            return 0;
        }
        TemporalNode n;
        n.op = op;
        formula_.nodes.push_back(n);
        return static_cast<std::uint32_t>(formula_.nodes.size() - 1);
    }

    void printFormula(std::uint32_t root, std::string &out) const
    {
        printNode(net_, formula_, root, 0, false, false, out);
    }

    std::uint32_t parseImplies()
    {
        DepthGuard depth(depth_);
        if (depth_ > 128) {
            fail("formula is nested too deeply");
            return 0;
        }
        const std::uint32_t left = parseOr();
        if (!ok_)
            return 0;
        if ((checkWord("IMPLIES") && !isPlace("IMPLIES")) || check(TokenType::Arrow)) {
            take();
            const std::uint32_t right = parseImplies();
            if (!ok_)
                return 0;
            const std::uint32_t idx = add(TemporalOp::Implies);
            if (!ok_)
                return 0;
            formula_.nodes[idx].left = left;
            formula_.nodes[idx].right = right;
            return idx;
        }
        return left;
    }

    std::uint32_t parseOr()
    {
        std::uint32_t left = parseAnd();
        while (ok_ && ((checkWord("OR") && !isPlace("OR")) || check(TokenType::OrOr))) {
            take();
            const std::uint32_t right = parseAnd();
            if (!ok_)
                return 0;
            const std::uint32_t idx = add(TemporalOp::Or);
            if (!ok_)
                return 0;
            formula_.nodes[idx].left = left;
            formula_.nodes[idx].right = right;
            left = idx;
        }
        return left;
    }

    std::uint32_t parseAnd()
    {
        std::uint32_t left = parseUntil();
        while (ok_ && ((checkWord("AND") && !isPlace("AND")) || check(TokenType::AndAnd))) {
            take();
            const std::uint32_t right = parseUntil();
            if (!ok_)
                return 0;
            const std::uint32_t idx = add(TemporalOp::And);
            if (!ok_)
                return 0;
            formula_.nodes[idx].left = left;
            formula_.nodes[idx].right = right;
            left = idx;
        }
        return left;
    }

    std::uint32_t parseUntil()
    {
        DepthGuard depth(depth_);
        if (depth_ > 128) {
            fail("formula is nested too deeply");
            return 0;
        }
        const std::uint32_t left = parseUnary();
        if (!ok_)
            return 0;
        if ((checkWord("U") && !isPlace("U")) || (checkWord("UNTIL") && !isPlace("UNTIL"))) {
            take();
            const std::uint32_t right = parseUntil();
            if (!ok_)
                return 0;
            const std::uint32_t idx = add(TemporalOp::Until);
            if (!ok_)
                return 0;
            formula_.nodes[idx].left = left;
            formula_.nodes[idx].right = right;
            return idx;
        }
        return left;
    }

    std::uint32_t parseUnary()
    {
        DepthGuard depth(depth_);
        if (depth_ > 128) {
            fail("formula is nested too deeply");
            return 0;
        }
        if (check(TokenType::Bang) || (checkWord("NOT") && !isPlace("NOT"))) {
            take();
            const std::uint32_t child = parseUnary();
            if (!ok_)
                return 0;
            const std::uint32_t idx = add(TemporalOp::Not);
            if (!ok_)
                return 0;
            formula_.nodes[idx].left = child;
            return idx;
        }
        if ((checkWord("G") && !isPlace("G")) || (checkWord("ALWAYS") && !isPlace("ALWAYS"))) {
            take();
            const std::uint32_t child = parseUnary();
            if (!ok_)
                return 0;
            const std::uint32_t idx = add(TemporalOp::Always);
            if (!ok_)
                return 0;
            formula_.nodes[idx].left = child;
            return idx;
        }
        if ((checkWord("F") && !isPlace("F")) || (checkWord("EVENTUALLY") && !isPlace("EVENTUALLY"))) {
            take();
            const std::uint32_t child = parseUnary();
            if (!ok_)
                return 0;
            const std::uint32_t idx = add(TemporalOp::Eventually);
            if (!ok_)
                return 0;
            formula_.nodes[idx].left = child;
            return idx;
        }
        if ((checkWord("X") && !isPlace("X")) || (checkWord("NEXT") && !isPlace("NEXT"))) {
            take();
            const std::uint32_t child = parseUnary();
            if (!ok_)
                return 0;
            const std::uint32_t idx = add(TemporalOp::Next);
            if (!ok_)
                return 0;
            formula_.nodes[idx].left = child;
            return idx;
        }
        return parsePrimary();
    }

    std::uint32_t parsePrimary()
    {
        if (check(TokenType::LParen)) {
            take();
            const std::uint32_t inner = parseImplies();
            if (!ok_)
                return 0;
            if (!check(TokenType::RParen)) {
                fail("expected ')'");
                return 0;
            }
            take();
            return inner;
        }
        if (!check(TokenType::Ident)) {
            fail("expected a place or '('");
            return 0;
        }
        const Token atom = take();
        const auto place = net_.findPlace(atom.text);
        if (!place) {
            fail("unknown place \"" + atom.text + "\"");
            return 0;
        }
        TokenCount threshold = 1;
        if (check(TokenType::Ge)) {
            take();
            if (!check(TokenType::Ident)) {
                fail("expected a token count after >=");
                return 0;
            }
            const Token number = take();
            if (number.text.empty()
                || !std::all_of(number.text.begin(), number.text.end(),
                                [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; })) {
                fail("token count must be a whole number");
                return 0;
            }
            unsigned long long value = 0;
            for (char c : number.text) {
                value = value * 10 + static_cast<unsigned long long>(c - '0');
                if (value > 4294967295ull) {
                    fail("token count does not fit in 32 bits");
                    return 0;
                }
            }
            if (value == 0) {
                fail("token count must be at least 1");
                return 0;
            }
            threshold = static_cast<TokenCount>(value);
        }
        const std::uint32_t idx = add(TemporalOp::Atom);
        if (!ok_)
            return 0;
        formula_.nodes[idx].place = *place;
        formula_.nodes[idx].threshold = threshold;
        return idx;
    }

    struct DepthGuard {
        explicit DepthGuard(int &depth) : depth_(depth) { ++depth_; }
        ~DepthGuard() { --depth_; }
        int &depth_;
    };

    const Net &net_;
    std::vector<Token> tokens_;
    TemporalFormula &formula_;
    std::string &canonical_;
    std::string &error_;
    std::size_t pos_ = 0;
    int depth_ = 0;
    bool ok_ = true;
};

TemporalTruth evalNode(const TemporalFormula &formula, std::uint32_t index,
                       const std::vector<TemporalValuation> &trace, std::size_t pos, bool atEnd);

TemporalTruth evalAtom(const TemporalNode &n, const std::vector<TemporalValuation> &trace,
                       std::size_t pos)
{
    if (pos >= trace.size() || trace[pos].empty)
        return TemporalTruth::Unknown;
    const TemporalValuation &v = trace[pos];
    if (n.place >= v.minTokens.size() || n.place >= v.maxTokens.size())
        return TemporalTruth::Unknown;
    if (v.minTokens[n.place] >= n.threshold)
        return TemporalTruth::True;
    if (v.maxTokens[n.place] < n.threshold)
        return TemporalTruth::False;
    return TemporalTruth::Unknown;
}

TemporalTruth evalAnd(TemporalTruth a, TemporalTruth b)
{
    if (a == TemporalTruth::False || b == TemporalTruth::False)
        return TemporalTruth::False;
    if (a == TemporalTruth::Unknown || b == TemporalTruth::Unknown)
        return TemporalTruth::Unknown;
    return TemporalTruth::True;
}

TemporalTruth evalOr(TemporalTruth a, TemporalTruth b)
{
    if (a == TemporalTruth::True || b == TemporalTruth::True)
        return TemporalTruth::True;
    if (a == TemporalTruth::Unknown || b == TemporalTruth::Unknown)
        return TemporalTruth::Unknown;
    return TemporalTruth::False;
}

TemporalTruth evalNot(TemporalTruth a)
{
    switch (a) {
    case TemporalTruth::False:   return TemporalTruth::True;
    case TemporalTruth::True:    return TemporalTruth::False;
    case TemporalTruth::Unknown: return TemporalTruth::Unknown;
    }
    return TemporalTruth::Unknown;
}

TemporalTruth evalNode(const TemporalFormula &formula, std::uint32_t index,
                       const std::vector<TemporalValuation> &trace, std::size_t pos, bool atEnd)
{
    const TemporalNode &n = formula.nodes[index];
    switch (n.op) {
    case TemporalOp::Atom:
        return evalAtom(n, trace, pos);
    case TemporalOp::Not:
        return evalNot(evalNode(formula, n.left, trace, pos, atEnd));
    case TemporalOp::And:
        return evalAnd(evalNode(formula, n.left, trace, pos, atEnd),
                       evalNode(formula, n.right, trace, pos, atEnd));
    case TemporalOp::Or:
        return evalOr(evalNode(formula, n.left, trace, pos, atEnd),
                      evalNode(formula, n.right, trace, pos, atEnd));
    case TemporalOp::Implies:
        return evalOr(evalNot(evalNode(formula, n.left, trace, pos, atEnd)),
                      evalNode(formula, n.right, trace, pos, atEnd));
    case TemporalOp::Always: {
        bool unknown = false;
        for (std::size_t i = pos; i < trace.size(); ++i) {
            const TemporalTruth t = evalNode(formula, n.left, trace, i, atEnd);
            if (t == TemporalTruth::False)
                return TemporalTruth::False;
            if (t == TemporalTruth::Unknown)
                unknown = true;
        }
        if (!atEnd)
            return TemporalTruth::Unknown;  // the future may still falsify it
        return unknown ? TemporalTruth::Unknown : TemporalTruth::True;
    }
    case TemporalOp::Eventually: {
        bool unknown = false;
        for (std::size_t i = pos; i < trace.size(); ++i) {
            const TemporalTruth t = evalNode(formula, n.left, trace, i, atEnd);
            if (t == TemporalTruth::True)
                return TemporalTruth::True;
            if (t == TemporalTruth::Unknown)
                unknown = true;
        }
        if (!atEnd)
            return TemporalTruth::Unknown;  // the future may still witness it
        return unknown ? TemporalTruth::Unknown : TemporalTruth::False;
    }
    case TemporalOp::Next:
        if (pos + 1 >= trace.size())
            return atEnd ? TemporalTruth::False : TemporalTruth::Unknown;
        return evalNode(formula, n.left, trace, pos + 1, atEnd);
    case TemporalOp::Until: {
        // φ U ψ  ⇔  ψ ∨ (φ ∧ X(φ U ψ)) on a finite trace; past the
        // end the deferred obligation is definitely false (LTLf) or still
        // unknown while the run is open.
        TemporalTruth next = atEnd ? TemporalTruth::False : TemporalTruth::Unknown;
        for (std::size_t i = trace.size(); i > pos; --i) {
            const std::size_t j = i - 1;
            const TemporalTruth left = evalNode(formula, n.left, trace, j, atEnd);
            const TemporalTruth right = evalNode(formula, n.right, trace, j, atEnd);
            next = evalOr(right, evalAnd(left, next));
        }
        return next;
    }
    }
    return TemporalTruth::Unknown;
}

}  // namespace

bool parseTemporalFormula(const Net &net, const std::string &text, TemporalFormula &out,
                          std::string &canonical, std::string &error)
{
    out.nodes.clear();
    out.root = 0;
    canonical.clear();
    error.clear();
    if (text.empty()) {
        error = "formula is empty";
        return false;
    }
    if (text.size() > 4096) {
        error = "formula is longer than 4096 characters";
        return false;
    }
    std::vector<Token> tokens;
    if (!lex(text, tokens, error))
        return false;
    Parser parser(net, std::move(tokens), out, canonical, error);
    if (!parser.run())
        return false;
    return true;
}

TemporalTruth evaluateTemporal(const TemporalFormula &formula,
                               const std::vector<TemporalValuation> &trace,
                               std::size_t pos, bool atEnd)
{
    if (formula.nodes.empty() || pos >= trace.size())
        return TemporalTruth::Unknown;
    return evalNode(formula, formula.root, trace, pos, atEnd);
}

namespace {

constexpr std::size_t kResidualNodeCap = 512;
constexpr std::size_t kResidualHardCap = 16384;
constexpr std::size_t kResidualPoolLimit = 65536;

std::uint64_t mixHash(std::uint64_t h, std::uint64_t v)
{
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h;
}

}  // namespace

struct TemporalResidual::Node {
    enum class Op : unsigned char {
        Atom,
        Not,
        And,
        Or,
        Always,
        Eventually,
        Next,
        Until,
        Const
    };

    Op op = Op::Const;
    PlaceIndex place = 0;
    TokenCount threshold = 1;
    TemporalTruth truth = TemporalTruth::Unknown;
    std::shared_ptr<const Node> left;
    std::shared_ptr<const Node> right;
    std::uint64_t hash = 0;
    std::size_t treeSize = 1;
};

struct TemporalResidual::Pool {
    struct Key {
        int op = 0;
        PlaceIndex place = 0;
        TokenCount threshold = 0;
        int truth = 0;
        const Node *left = nullptr;
        const Node *right = nullptr;

        bool operator==(const Key &o) const
        {
            return op == o.op && place == o.place && threshold == o.threshold && truth == o.truth
                   && left == o.left && right == o.right;
        }
    };
    struct KeyHash {
        std::size_t operator()(const Key &k) const
        {
            std::uint64_t h = static_cast<std::uint64_t>(static_cast<unsigned char>(k.op));
            h = mixHash(h, static_cast<std::uint64_t>(k.place));
            h = mixHash(h, static_cast<std::uint64_t>(k.threshold));
            h = mixHash(h, static_cast<std::uint64_t>(k.truth));
            h = mixHash(h, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(k.left)));
            h = mixHash(h, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(k.right)));
            return static_cast<std::size_t>(h);
        }
    };

    std::unordered_map<Key, std::shared_ptr<const Node>, KeyHash> intern;
    std::shared_ptr<const Node> trueNode;
    std::shared_ptr<const Node> falseNode;
    std::shared_ptr<const Node> unknownNode;

    Pool()
    {
        trueNode = makeConstNode(TemporalTruth::True);
        falseNode = makeConstNode(TemporalTruth::False);
        unknownNode = makeConstNode(TemporalTruth::Unknown);
    }

    std::shared_ptr<const Node> makeConstNode(TemporalTruth truth)
    {
        auto n = std::make_shared<Node>();
        n->op = Node::Op::Const;
        n->truth = truth;
        n->treeSize = 1;
        std::uint64_t h = mixHash(0x726573696475616cull, static_cast<std::uint64_t>(n->op));
        n->hash = mixHash(h, static_cast<std::uint64_t>(truth));
        return n;
    }

    std::shared_ptr<const Node> constant(TemporalTruth truth)
    {
        switch (truth) {
        case TemporalTruth::True:    return trueNode;
        case TemporalTruth::False:   return falseNode;
        case TemporalTruth::Unknown: return unknownNode;
        }
        return unknownNode;
    }

    std::size_t cappedSize(std::size_t a, std::size_t b) const
    {
        const std::size_t cap = kResidualHardCap + 1;
        if (a >= cap || b >= cap)
            return cap;
        const std::size_t sum = 1 + a + b;
        return sum > cap ? cap : sum;
    }

    std::shared_ptr<const Node> raw(Node::Op op, PlaceIndex place, TokenCount threshold,
                                    TemporalTruth truth, std::shared_ptr<const Node> left,
                                    std::shared_ptr<const Node> right)
    {
        Key k;
        k.op = static_cast<int>(op);
        k.place = place;
        k.threshold = threshold;
        k.truth = static_cast<int>(truth);
        k.left = left.get();
        k.right = right.get();
        const auto found = intern.find(k);
        if (found != intern.end())
            return found->second;
        if (intern.size() >= kResidualPoolLimit)
            intern.clear();

        auto n = std::make_shared<Node>();
        n->op = op;
        n->place = place;
        n->threshold = threshold;
        n->truth = truth;
        n->left = std::move(left);
        n->right = std::move(right);
        const std::size_t ls = n->left ? n->left->treeSize : 0;
        const std::size_t rs = n->right ? n->right->treeSize : 0;
        n->treeSize = cappedSize(ls, rs);
        std::uint64_t h = mixHash(0x726573696475616cull, static_cast<std::uint64_t>(n->op));
        h = mixHash(h, static_cast<std::uint64_t>(place));
        h = mixHash(h, static_cast<std::uint64_t>(threshold));
        h = mixHash(h, static_cast<std::uint64_t>(truth));
        if (n->left)
            h = mixHash(h, n->left->hash);
        if (n->right)
            h = mixHash(h, n->right->hash);
        n->hash = h;
        intern.emplace(k, n);
        return n;
    }

    std::shared_ptr<const Node> makeNot(std::shared_ptr<const Node> a)
    {
        if (!a)
            return unknownNode;
        if (a->op == Node::Op::Const) {
            switch (a->truth) {
            case TemporalTruth::True:    return falseNode;
            case TemporalTruth::False:   return trueNode;
            case TemporalTruth::Unknown: return unknownNode;
            }
        }
        if (a->op == Node::Op::Not)
            return a->left ? a->left : unknownNode;
        return raw(Node::Op::Not, 0, 1, TemporalTruth::Unknown, std::move(a), nullptr);
    }

    void collect(Node::Op op, const std::shared_ptr<const Node> &a,
                 std::vector<std::shared_ptr<const Node>> &out)
    {
        if (!a)
            return;
        if (a->op == op) {
            collect(op, a->left, out);
            collect(op, a->right, out);
            return;
        }
        out.push_back(a);
    }

    std::shared_ptr<const Node> makeAnd(std::shared_ptr<const Node> a,
                                        std::shared_ptr<const Node> b)
    {
        if (!a || !b)
            return unknownNode;
        if ((a->op == Node::Op::Const && a->truth == TemporalTruth::False)
            || (b->op == Node::Op::Const && b->truth == TemporalTruth::False))
            return falseNode;
        if (a->op == Node::Op::Const && a->truth == TemporalTruth::True)
            return b;
        if (b->op == Node::Op::Const && b->truth == TemporalTruth::True)
            return a;
        std::vector<std::shared_ptr<const Node>> parts;
        collect(Node::Op::And, a, parts);
        collect(Node::Op::And, b, parts);
        std::vector<std::shared_ptr<const Node>> out;
        bool hasUnknown = false;
        for (const auto &p : parts) {
            if (!p)
                continue;
            if (p->op == Node::Op::Const) {
                if (p->truth == TemporalTruth::True)
                    continue;
                if (p->truth == TemporalTruth::False)
                    return falseNode;
                if (hasUnknown)
                    continue;
                hasUnknown = true;
            }
            bool seen = false;
            for (const auto &q : out)
                if (q.get() == p.get()) {
                    seen = true;
                    break;
                }
            if (!seen)
                out.push_back(p);
        }
        if (out.empty())
            return trueNode;
        if (out.size() == 1)
            return out[0];
        std::stable_sort(out.begin(), out.end(), [](const auto &x, const auto &y) {
            return x->hash < y->hash;
        });
        auto result = out[0];
        for (std::size_t i = 1; i < out.size(); ++i)
            result = raw(Node::Op::And, 0, 1, TemporalTruth::Unknown, result, out[i]);
        return result;
    }

    std::shared_ptr<const Node> makeOr(std::shared_ptr<const Node> a,
                                       std::shared_ptr<const Node> b)
    {
        if (!a || !b)
            return unknownNode;
        if ((a->op == Node::Op::Const && a->truth == TemporalTruth::True)
            || (b->op == Node::Op::Const && b->truth == TemporalTruth::True))
            return trueNode;
        if (a->op == Node::Op::Const && a->truth == TemporalTruth::False)
            return b;
        if (b->op == Node::Op::Const && b->truth == TemporalTruth::False)
            return a;
        std::vector<std::shared_ptr<const Node>> parts;
        collect(Node::Op::Or, a, parts);
        collect(Node::Op::Or, b, parts);
        std::vector<std::shared_ptr<const Node>> out;
        bool hasUnknown = false;
        for (const auto &p : parts) {
            if (!p)
                continue;
            if (p->op == Node::Op::Const) {
                if (p->truth == TemporalTruth::False)
                    continue;
                if (p->truth == TemporalTruth::True)
                    return trueNode;
                if (hasUnknown)
                    continue;
                hasUnknown = true;
            }
            bool seen = false;
            for (const auto &q : out)
                if (q.get() == p.get()) {
                    seen = true;
                    break;
                }
            if (!seen)
                out.push_back(p);
        }
        if (out.empty())
            return falseNode;
        if (out.size() == 1)
            return out[0];
        std::stable_sort(out.begin(), out.end(), [](const auto &x, const auto &y) {
            return x->hash < y->hash;
        });
        auto result = out[0];
        for (std::size_t i = 1; i < out.size(); ++i)
            result = raw(Node::Op::Or, 0, 1, TemporalTruth::Unknown, result, out[i]);
        return result;
    }

    std::shared_ptr<const Node> makeAlways(std::shared_ptr<const Node> a)
    {
        if (a && a->op == Node::Op::Const && a->truth == TemporalTruth::True)
            return trueNode;
        return raw(Node::Op::Always, 0, 1, TemporalTruth::Unknown, std::move(a), nullptr);
    }

    std::shared_ptr<const Node> makeEventually(std::shared_ptr<const Node> a)
    {
        if (a && a->op == Node::Op::Const && a->truth == TemporalTruth::False)
            return falseNode;
        return raw(Node::Op::Eventually, 0, 1, TemporalTruth::Unknown, std::move(a), nullptr);
    }

    std::shared_ptr<const Node> makeNext(std::shared_ptr<const Node> a)
    {
        if (a && a->op == Node::Op::Const && a->truth == TemporalTruth::False)
            return falseNode;
        return raw(Node::Op::Next, 0, 1, TemporalTruth::Unknown, std::move(a), nullptr);
    }

    std::shared_ptr<const Node> makeUntil(std::shared_ptr<const Node> a,
                                          std::shared_ptr<const Node> b)
    {
        if (!a || !b)
            return unknownNode;
        // False U b is b on every nonempty suffix; on the empty suffix the
        // Until is false, so the substitution is only exact when b is also
        // false at the end. True U b is F b, and a U False is always false.
        if (a->op == Node::Op::Const && a->truth == TemporalTruth::False) {
            if (evalEnd(b) == TemporalTruth::False)
                return b;
            return raw(Node::Op::Until, 0, 1, TemporalTruth::Unknown, std::move(a), std::move(b));
        }
        if (a->op == Node::Op::Const && a->truth == TemporalTruth::True)
            return makeEventually(b);
        if (b->op == Node::Op::Const && b->truth == TemporalTruth::False)
            return falseNode;
        return raw(Node::Op::Until, 0, 1, TemporalTruth::Unknown, std::move(a), std::move(b));
    }

    std::shared_ptr<const Node> importNode(const TemporalFormula &formula, std::uint32_t index,
                                           std::vector<std::shared_ptr<const Node>> &memo)
    {
        if (index >= formula.nodes.size())
            return unknownNode;
        if (memo[index])
            return memo[index];
        const TemporalNode &n = formula.nodes[index];
        std::shared_ptr<const Node> result;
        switch (n.op) {
        case TemporalOp::Atom:
            result = raw(Node::Op::Atom, n.place, n.threshold, TemporalTruth::Unknown, nullptr, nullptr);
            break;
        case TemporalOp::Not:
            result = makeNot(importNode(formula, n.left, memo));
            break;
        case TemporalOp::And:
            result = makeAnd(importNode(formula, n.left, memo), importNode(formula, n.right, memo));
            break;
        case TemporalOp::Or:
            result = makeOr(importNode(formula, n.left, memo), importNode(formula, n.right, memo));
            break;
        case TemporalOp::Implies:
            result = makeOr(makeNot(importNode(formula, n.left, memo)),
                            importNode(formula, n.right, memo));
            break;
        case TemporalOp::Always:
            result = makeAlways(importNode(formula, n.left, memo));
            break;
        case TemporalOp::Eventually:
            result = makeEventually(importNode(formula, n.left, memo));
            break;
        case TemporalOp::Next:
            result = makeNext(importNode(formula, n.left, memo));
            break;
        case TemporalOp::Until:
            result = makeUntil(importNode(formula, n.left, memo), importNode(formula, n.right, memo));
            break;
        }
        memo[index] = result;
        return result;
    }

    TemporalTruth atomTruth(const Node &n, const TemporalValuation &v) const
    {
        if (v.empty)
            return TemporalTruth::Unknown;
        if (n.place >= v.minTokens.size() || n.place >= v.maxTokens.size())
            return TemporalTruth::Unknown;
        if (v.minTokens[n.place] >= n.threshold)
            return TemporalTruth::True;
        if (v.maxTokens[n.place] < n.threshold)
            return TemporalTruth::False;
        return TemporalTruth::Unknown;
    }

    std::shared_ptr<const Node> derive(
        const std::shared_ptr<const Node> &node, const TemporalValuation &v,
        std::unordered_map<const Node *, std::shared_ptr<const Node>> &memo)
    {
        if (!node)
            return unknownNode;
        const auto found = memo.find(node.get());
        if (found != memo.end())
            return found->second;
        std::shared_ptr<const Node> result;
        switch (node->op) {
        case Node::Op::Atom:
            result = constant(atomTruth(*node, v));
            break;
        case Node::Op::Const:
            result = node;
            break;
        case Node::Op::Not:
            result = makeNot(derive(node->left, v, memo));
            break;
        case Node::Op::And:
            result = makeAnd(derive(node->left, v, memo), derive(node->right, v, memo));
            break;
        case Node::Op::Or:
            result = makeOr(derive(node->left, v, memo), derive(node->right, v, memo));
            break;
        case Node::Op::Always:
            result = makeAnd(derive(node->left, v, memo), makeAlways(node->left));
            break;
        case Node::Op::Eventually:
            result = makeOr(derive(node->left, v, memo), makeEventually(node->left));
            break;
        case Node::Op::Next:
            result = node->left ? node->left : unknownNode;
            break;
        case Node::Op::Until:
            result = makeOr(derive(node->right, v, memo),
                            makeAnd(derive(node->left, v, memo), makeUntil(node->left, node->right)));
            break;
        }
        memo.emplace(node.get(), result);
        return result;
    }

    TemporalTruth openTruth(const std::shared_ptr<const Node> &node) const
    {
        if (!node || node->op != Node::Op::Const)
            return TemporalTruth::Unknown;
        if (node->truth == TemporalTruth::True)
            return TemporalTruth::True;
        if (node->truth == TemporalTruth::False)
            return TemporalTruth::False;
        return TemporalTruth::Unknown;
    }

    TemporalTruth evalEnd(const std::shared_ptr<const Node> &node) const
    {
        if (!node)
            return TemporalTruth::Unknown;
        switch (node->op) {
        case Node::Op::Atom:
            return TemporalTruth::False;
        case Node::Op::Const:
            return node->truth;
        case Node::Op::Not:
            return evalNot(evalEnd(node->left));
        case Node::Op::And:
            return evalAnd(evalEnd(node->left), evalEnd(node->right));
        case Node::Op::Or:
            return evalOr(evalEnd(node->left), evalEnd(node->right));
        case Node::Op::Always:
            return TemporalTruth::True;  // an empty suffix satisfies G vacuously
        case Node::Op::Eventually:
            return TemporalTruth::False;
        case Node::Op::Next:
            return TemporalTruth::False;  // X at the last position is false
        case Node::Op::Until:
            return TemporalTruth::False;  // no future witness remains
        }
        return TemporalTruth::Unknown;
    }

    bool same(const std::shared_ptr<const Node> &a, const std::shared_ptr<const Node> &b) const
    {
        if (a.get() == b.get())
            return true;
        if (!a || !b)
            return false;
        if (a->op != b->op || a->place != b->place || a->threshold != b->threshold
            || a->truth != b->truth)
            return false;
        return same(a->left, b->left) && same(a->right, b->right);
    }

    int precedence(Node::Op op) const
    {
        switch (op) {
        case Node::Op::Or:         return 2;
        case Node::Op::And:        return 3;
        case Node::Op::Until:      return 4;
        case Node::Op::Not:
        case Node::Op::Always:
        case Node::Op::Eventually:
        case Node::Op::Next:       return 5;
        case Node::Op::Atom:
        case Node::Op::Const:      return 6;
        }
        return 0;
    }

    bool rightAssoc(Node::Op op) const { return op == Node::Op::Until; }

    void print(const Net &net, const std::shared_ptr<const Node> &node, int parentPrec,
               bool parentRightAssoc, bool rightChild, std::string &out) const
    {
        if (!node) {
            out += "UNKNOWN";
            return;
        }
        const int prec = precedence(node->op);
        bool paren = prec < parentPrec;
        if (!paren && prec == parentPrec && parentPrec != 0) {
            if (parentRightAssoc)
                paren = !rightChild;
            else
                paren = rightChild;
        }
        if (paren)
            out += '(';
        switch (node->op) {
        case Node::Op::Atom:
            out += net.places[node->place].id;
            if (node->threshold != 1)
                out += " >= " + std::to_string(node->threshold);
            break;
        case Node::Op::Const:
            out += node->truth == TemporalTruth::True
                       ? "TRUE"
                       : (node->truth == TemporalTruth::False ? "FALSE" : "UNKNOWN");
            break;
        case Node::Op::Not:
            out += "NOT ";
            print(net, node->left, prec, true, true, out);
            break;
        case Node::Op::Always:
            out += "G ";
            print(net, node->left, prec, true, true, out);
            break;
        case Node::Op::Eventually:
            out += "F ";
            print(net, node->left, prec, true, true, out);
            break;
        case Node::Op::Next:
            out += "X ";
            print(net, node->left, prec, true, true, out);
            break;
        case Node::Op::And:
        case Node::Op::Or:
        case Node::Op::Until:
            print(net, node->left, prec, rightAssoc(node->op), false, out);
            out += node->op == Node::Op::And ? " AND " : (node->op == Node::Op::Or ? " OR " : " U ");
            print(net, node->right, prec, rightAssoc(node->op), true, out);
            break;
        }
        if (paren)
            out += ')';
    }

    // DeepSeek V4.1 Flash (T22, 25 December 2026): an unambiguous
    // serialization of the residual structure, independent of pool pointers
    // and interning order. Tags and parentheses delimit structure; an atom's
    // place id is length-prefixed, so names containing punctuation cannot
    // collide with constants or operators.
    void appendStableId(const Net &net, const Node *node, std::string &out) const
    {
        if (!node) {
            out += "NULL";
            return;
        }
        switch (node->op) {
        case Node::Op::Const:
            out += "CONST(";
            out += node->truth == TemporalTruth::True
                       ? "TRUE"
                       : (node->truth == TemporalTruth::False ? "FALSE" : "UNKNOWN");
            out += ')';
            break;
        case Node::Op::Atom:
            if (node->place < net.places.size()) {
                const std::string &name = net.places[node->place].id;
                out += "ATOM(";
                out += std::to_string(name.size());
                out += ':';
                out += name;
                out += ':';
                out += std::to_string(node->threshold);
                out += ')';
            } else {
                out += "ATOM_OUT_OF_RANGE(";
                out += std::to_string(node->place);
                out += ':';
                out += std::to_string(node->threshold);
                out += ')';
            }
            break;
        case Node::Op::Not:
            out += "NOT(";
            appendStableId(net, node->left.get(), out);
            out += ')';
            break;
        case Node::Op::And:
        case Node::Op::Or:
        case Node::Op::Until: {
            out += node->op == Node::Op::And ? "AND(" : (node->op == Node::Op::Or ? "OR(" : "U(");
            appendStableId(net, node->left.get(), out);
            out += ',';
            appendStableId(net, node->right.get(), out);
            out += ')';
            break;
        }
        case Node::Op::Always:
            out += "G(";
            appendStableId(net, node->left.get(), out);
            out += ')';
            break;
        case Node::Op::Eventually:
            out += "F(";
            appendStableId(net, node->left.get(), out);
            out += ')';
            break;
        case Node::Op::Next:
            out += "X(";
            appendStableId(net, node->left.get(), out);
            out += ')';
            break;
        }
    }

    bool propositional(const Node *node) const
    {
        if (!node)
            return false;
        switch (node->op) {
        case Node::Op::Atom:
        case Node::Op::Const:
            return true;
        case Node::Op::Not:
            return propositional(node->left.get());
        case Node::Op::And:
        case Node::Op::Or:
            return propositional(node->left.get()) && propositional(node->right.get());
        case Node::Op::Always:
        case Node::Op::Eventually:
        case Node::Op::Next:
        case Node::Op::Until:
            return false;
        }
        return false;
    }

    bool memoryless(const Node *node) const
    {
        return node && node->op == Node::Op::Always && propositional(node->left.get());
    }
};

TemporalResidual::TemporalResidual() = default;

TemporalResidual::TemporalResidual(const TemporalFormula &formula)
{
    if (formula.nodes.empty() || formula.root >= formula.nodes.size())
        return;
    pool_ = std::make_shared<Pool>();
    std::vector<std::shared_ptr<const Node>> memo(formula.nodes.size());
    root_ = pool_->importNode(formula, formula.root, memo);
    if (root_)
        nodeLimit_ = std::min(kResidualHardCap,
                              std::max(kResidualNodeCap, root_->treeSize * 2));
}

TemporalResidual::TemporalResidual(const TemporalResidual &other) = default;
TemporalResidual &TemporalResidual::operator=(const TemporalResidual &other) = default;
TemporalResidual::TemporalResidual(TemporalResidual &&other) noexcept = default;
TemporalResidual &TemporalResidual::operator=(TemporalResidual &&other) noexcept = default;
TemporalResidual::~TemporalResidual() = default;

bool TemporalResidual::valid() const
{
    return pool_ != nullptr && root_ != nullptr;
}

TemporalTruth TemporalResidual::observe(const TemporalValuation &valuation)
{
    if (!valid() || capped_)
        return TemporalTruth::Unknown;
    std::unordered_map<const Node *, std::shared_ptr<const Node>> memo;
    std::shared_ptr<const Node> next = pool_->derive(root_, valuation, memo);
    if (!next || next->treeSize > nodeLimit_) {
        capped_ = true;
        root_ = pool_->constant(TemporalTruth::Unknown);
        return TemporalTruth::Unknown;
    }
    root_ = std::move(next);
    return pool_->openTruth(root_);
}

TemporalTruth TemporalResidual::atEnd() const
{
    if (!valid())
        return TemporalTruth::Unknown;
    return pool_->evalEnd(root_);
}

std::uint64_t TemporalResidual::key() const
{
    if (!root_)
        return 0;
    // DeepSeek V4.1 Flash (T22, 25 December 2026): a capped residual is the
    // conservative Unknown, not the ordinary Unknown constant. Mix the cap
    // flag into the structural fingerprint so the two never share a key.
    std::uint64_t h = mixHash(0x7265736964756b31ull, root_->hash);
    return mixHash(h, capped_ ? 1ull : 0ull);
}

std::string TemporalResidual::text(const Net &net) const
{
    if (!root_)
        return "UNKNOWN";
    std::string out;
    pool_->print(net, root_, 0, false, false, out);
    return out;
}

std::string TemporalResidual::stableId(const Net &net) const
{
    if (!valid())
        return "invalid";
    std::string out = capped_ ? "r1:capped:" : "r1:";
    pool_->appendStableId(net, root_.get(), out);
    return out;
}

bool TemporalResidual::isConstant() const
{
    return root_ && root_->op == Node::Op::Const;
}

TemporalTruth TemporalResidual::constantTruth() const
{
    if (!isConstant())
        return TemporalTruth::Unknown;
    return root_->truth;
}

bool TemporalResidual::isDefiniteConstant() const
{
    return isConstant() && root_->truth != TemporalTruth::Unknown;
}

bool TemporalResidual::isMemoryless() const
{
    return valid() && !capped_ && pool_->memoryless(root_.get());
}

bool TemporalResidual::accepting(TemporalKind kind) const
{
    if (!valid())
        return false;
    const TemporalTruth truth = atEnd();
    switch (kind) {
    case TemporalKind::Require:
    case TemporalKind::Seek:
        return truth == TemporalTruth::True;
    case TemporalKind::Forbid:
        return truth == TemporalTruth::False;
    }
    return false;
}

bool TemporalResidual::operator==(const TemporalResidual &other) const
{
    // DeepSeek V4.1 Flash (T22): a capped residual and an ordinary Unknown
    // residual have the same root node but are distinct states.
    if (capped_ != other.capped_)
        return false;
    if (root_.get() == other.root_.get())
        return true;
    if (!root_ || !other.root_ || !pool_ || !other.pool_)
        return false;
    if (root_->hash != other.root_->hash)
        return false;
    return pool_->same(root_, other.root_);
}

TemporalResidualTuple normalizeResidualTuple(const std::vector<TemporalResidual> &residuals,
                                             const Net &net)
{
    TemporalResidualTuple out;
    out.reserve(residuals.size());
    for (std::size_t i = 0; i < residuals.size(); ++i) {
        const TemporalResidual &residual = residuals[i];
        if (!residual.valid() || residual.isDefiniteConstant() || residual.isMemoryless())
            continue;
        TemporalResidualEntry entry;
        entry.propertyIndex = i;
        entry.id = residual.stableId(net);
        out.push_back(std::move(entry));
    }
    return out;
}

bool acceptingProduct(const std::vector<TemporalResidual> &residuals,
                      const std::vector<TemporalKind> &kinds)
{
    if (residuals.empty() || residuals.size() != kinds.size())
        return false;
    for (std::size_t i = 0; i < residuals.size(); ++i)
        if (!residuals[i].accepting(kinds[i]))
            return false;
    return true;
}

TemporalVacuityTracker::TemporalVacuityTracker(const TemporalResidual &initial)
    : initial_(initial)
{
}

void TemporalVacuityTracker::reset(const TemporalResidual &initial)
{
    initial_ = initial;
    leftInitial_ = false;
}

void TemporalVacuityTracker::observe(const TemporalResidual &current)
{
    if (!leftInitial_ && !(current == initial_))
        leftInitial_ = true;
}

namespace {

bool temporalNodeIsPropositional(const TemporalFormula &formula, std::uint32_t index,
                                 std::vector<signed char> &memo)
{
    if (index >= formula.nodes.size())
        return false;
    if (memo[index] != -1)
        return memo[index] != 0;
    memo[index] = 0;  // guard against a malformed cycle
    const TemporalNode &n = formula.nodes[index];
    bool ok = false;
    switch (n.op) {
    case TemporalOp::Atom:
        ok = true;
        break;
    case TemporalOp::Not:
        ok = temporalNodeIsPropositional(formula, n.left, memo);
        break;
    case TemporalOp::And:
    case TemporalOp::Or:
    case TemporalOp::Implies:
        ok = temporalNodeIsPropositional(formula, n.left, memo)
             && temporalNodeIsPropositional(formula, n.right, memo);
        break;
    case TemporalOp::Always:
    case TemporalOp::Eventually:
    case TemporalOp::Next:
    case TemporalOp::Until:
        ok = false;
        break;
    }
    memo[index] = ok ? 1 : 0;
    return ok;
}

bool temporalFormulaIsPropositional(const TemporalFormula &formula)
{
    if (formula.nodes.empty() || formula.root >= formula.nodes.size())
        return false;
    std::vector<signed char> memo(formula.nodes.size(), -1);
    return temporalNodeIsPropositional(formula, formula.root, memo);
}

std::uint32_t copyTemporalSubtree(const TemporalFormula &src, std::uint32_t index,
                                  TemporalFormula &dst, std::vector<std::uint32_t> &memo)
{
    constexpr std::uint32_t kMissing = static_cast<std::uint32_t>(-1);
    if (index >= src.nodes.size())
        return kMissing;
    if (memo[index] != kMissing)
        return memo[index];
    const TemporalNode &n = src.nodes[index];
    TemporalNode copy = n;
    switch (n.op) {
    case TemporalOp::Atom:
        copy.left = 0;
        copy.right = 0;
        break;
    case TemporalOp::Not:
    case TemporalOp::Always:
    case TemporalOp::Eventually:
    case TemporalOp::Next: {
        const std::uint32_t left = copyTemporalSubtree(src, n.left, dst, memo);
        if (left == kMissing)
            return kMissing;
        copy.left = left;
        copy.right = 0;
        break;
    }
    case TemporalOp::And:
    case TemporalOp::Or:
    case TemporalOp::Implies:
    case TemporalOp::Until: {
        const std::uint32_t left = copyTemporalSubtree(src, n.left, dst, memo);
        if (left == kMissing)
            return kMissing;
        const std::uint32_t right = copyTemporalSubtree(src, n.right, dst, memo);
        if (right == kMissing)
            return kMissing;
        copy.left = left;
        copy.right = right;
        break;
    }
    }
    const std::uint32_t result = static_cast<std::uint32_t>(dst.nodes.size());
    dst.nodes.push_back(copy);
    memo[index] = result;
    return result;
}

}  // namespace

bool extractTemporalAntecedent(const TemporalFormula &formula, TemporalFormula &antecedent)
{
    antecedent.nodes.clear();
    antecedent.root = 0;
    if (formula.nodes.empty() || formula.root >= formula.nodes.size())
        return false;
    const TemporalNode &outer = formula.nodes[formula.root];
    if (outer.op != TemporalOp::Always || outer.left >= formula.nodes.size())
        return false;
    const TemporalNode &body = formula.nodes[outer.left];
    std::uint32_t antecedentIndex = 0;
    if (body.op == TemporalOp::Implies) {
        if (body.left >= formula.nodes.size() || body.right >= formula.nodes.size())
            return false;
        antecedentIndex = body.left;
    } else if (body.op == TemporalOp::Or) {
        if (body.left >= formula.nodes.size() || body.right >= formula.nodes.size())
            return false;
        const bool leftNot = formula.nodes[body.left].op == TemporalOp::Not;
        const bool rightNot = formula.nodes[body.right].op == TemporalOp::Not;
        if (leftNot == rightNot)
            return false;
        const std::uint32_t notIndex = leftNot ? body.left : body.right;
        const std::uint32_t child = formula.nodes[notIndex].left;
        if (child >= formula.nodes.size())
            return false;
        antecedentIndex = child;
    } else {
        return false;
    }

    std::vector<signed char> propMemo(formula.nodes.size(), -1);
    if (!temporalNodeIsPropositional(formula, antecedentIndex, propMemo))
        return false;

    TemporalFormula copied;
    constexpr std::uint32_t kMissing = static_cast<std::uint32_t>(-1);
    std::vector<std::uint32_t> copyMemo(formula.nodes.size(), kMissing);
    const std::uint32_t root = copyTemporalSubtree(formula, antecedentIndex, copied, copyMemo);
    if (root == kMissing)
        return false;
    copied.root = root;
    antecedent = std::move(copied);
    return true;
}

TemporalTruth evaluateTemporalAntecedent(const TemporalFormula &antecedent,
                                         const TemporalValuation &valuation)
{
    if (!temporalFormulaIsPropositional(antecedent))
        return TemporalTruth::Unknown;
    const std::vector<TemporalValuation> trace(1, valuation);
    return evaluateTemporal(antecedent, trace, 0, true);
}

}  // namespace pn
