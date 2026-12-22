#include "model/Temporal.h"

#include <algorithm>
#include <cctype>
#include <string>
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

}  // namespace pn
