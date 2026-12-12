#include "simpscript.h"

#include <QHash>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QSet>
#include <QThread>

#include <algorithm>

#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <variant>
#include <vector>

namespace SimpScript
{
class FunctionReference {};
namespace
{
struct Location
{
    qsizetype line = 1;
    qsizetype column = 1;
};

struct Diagnostic
{
    Location location;
    QString message;
};

[[noreturn]] void fail(Location location, const QString &message)
{
    throw Diagnostic{location, message};
}

enum class TokenKind
{
    Eof, Newline, Identifier, Property, Number, String,
    And, Break, Continue, Else, End, False, For, Foreach, Function, Global, If, In, Is,
    Not, Null, Or, Return, Step, Then, True, Var, When, While,
    Open, Close, Comma, Colon, Dot, Plus, Minus, Multiply, Divide, Remainder,
    Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual, Coalesce, AddAssign, SubtractAssign, MultiplyAssign, DivideAssign, RemainderAssign,
    OpenIndex, CloseIndex
};

using K = TokenKind;

struct Token
{
    K kind;
    Location location;
    QString text = {};
};

bool isIdentifierStart(QChar c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isDigit(QChar c)
{
    return c >= '0' && c <= '9';
}

bool isIdentifierPart(QChar c)
{
    return isIdentifierStart(c) || isDigit(c);
}

bool isHorizontalSpace(QChar c)
{
    return c == ' ' || c == '\t';
}

const QHash<QString, K> keywords = {
    {"and", K::And}, {"break", K::Break}, {"continue", K::Continue}, {"else", K::Else},
    {"end", K::End}, {"false", K::False}, {"for", K::For}, {"foreach", K::Foreach}, {"in", K::In}, {"function", K::Function},
    {"global", K::Global}, {"if", K::If}, {"is", K::Is}, {"not", K::Not}, {"null", K::Null},
    {"or", K::Or}, {"return", K::Return}, {"step", K::Step}, {"then", K::Then},
    {"true", K::True}, {"var", K::Var}, {"when", K::When}, {"while", K::While}
};
bool isIdentifier(const QString &name)
{
    return !name.isEmpty() && isIdentifierStart(name.front()) && !keywords.contains(name)
        && std::all_of(name.cbegin() + 1, name.cend(), isIdentifierPart);
}

std::vector<Token> lex(QString source)
{
    static const QHash<QString, K> punctuation = {
        {"[", K::OpenIndex}, {"]", K::CloseIndex}, {"(", K::Open}, {")", K::Close}, {",", K::Comma}, {":", K::Colon}, {".", K::Dot},
        {"+", K::Plus}, {"-", K::Minus}, {"*", K::Multiply}, {"/", K::Divide}, {"%", K::Remainder},
        {"=", K::Equal}, {"!=", K::NotEqual}, {"<", K::Less}, {"<=", K::LessEqual},
        {">", K::Greater}, {">=", K::GreaterEqual}, {"??", K::Coalesce},
        {"+=", K::AddAssign}, {"-=", K::SubtractAssign}, {"*=", K::MultiplyAssign}, {"/=", K::DivideAssign}, {"%=", K::RemainderAssign}
    };
    if (source.startsWith(QChar::ByteOrderMark))
        source.remove(0, 1);
    source.replace("\r\n", "\n").replace('\r', '\n');

    std::vector<Token> tokens;
    Location endOfLine;
    qsizetype lineNumber = 0;
    for (const auto &line : source.split('\n'))
    {
        ++lineNumber;
        qsizetype offset = 0;
        const auto character = [&line](qsizetype index) {
            return index < line.size() ? line.at(index) : QChar();
        };
        const auto skipSpace = [&] {
            while (isHorizontalSpace(character(offset)))
                ++offset;
        };
        skipSpace();
        if (offset == line.size() || character(offset) == '#')
            continue;

        if (line.mid(offset, 3) == "..." && isHorizontalSpace(character(offset + 3)))
        {
            if (tokens.empty())
                fail({lineNumber, offset + 1}, "Continuation without a preceding statement.");
            offset += 3;
        }
        else if (!tokens.empty())
            tokens.push_back({K::Newline, endOfLine});

        endOfLine = {lineNumber, line.size() + 1};
        while (offset < line.size())
        {
            skipSpace();
            if (offset == line.size() || character(offset) == '#')
                break;

            const auto start = offset;
            const Location location{lineNumber, start + 1};
            const auto first = character(offset++);
            if (isIdentifierStart(first))
            {
                while (isIdentifierPart(character(offset)))
                    ++offset;
                const auto word = line.mid(start, offset - start);
                tokens.push_back({keywords.value(word, K::Identifier), location, word});
            }
            else if (first == '@')
            {
                if (!isIdentifierStart(character(offset)))
                    fail(location, "Expected a property identifier after '@'.");
                while (isIdentifierPart(character(offset)))
                    ++offset;
                const auto name = line.mid(start + 1, offset - start - 1);
                if (!isIdentifier(name))
                    fail(location, "A property name cannot be a reserved word.");
                tokens.push_back({K::Property, location, '@' + name});
            }
            else if (isDigit(first))
            {
                const auto skipDigits = [&](auto predicate) {
                    const auto start = offset;
                    while (predicate(character(offset)))
                        ++offset;
                    if (offset == start)
                        fail(location, "Malformed numeric literal.");
                };
                if (first == '0' && (character(offset) == 'x' || character(offset) == 'X'))
                {
                    ++offset;
                    skipDigits([](QChar c) {
                        return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                    });
                }
                else
                {
                    while (isDigit(character(offset)))
                        ++offset;
                    if (character(offset) == '.' && isDigit(character(offset + 1)))
                    {
                        ++offset;
                        skipDigits(isDigit);
                    }
                    if (character(offset) == 'e' || character(offset) == 'E')
                    {
                        ++offset;
                        if (character(offset) == '+' || character(offset) == '-')
                            ++offset;
                        skipDigits(isDigit);
                    }
                }
                // A dot can also start a property suffix, which the parser validates.
                if (isIdentifierPart(character(offset))
                    || (character(offset) == '.' && isDigit(character(offset + 1))))
                    fail(location, "Malformed numeric literal.");
                tokens.push_back({K::Number, location, line.mid(start, offset - start)});
            }
            else if (first == '"')
            {
                QString value;
                while (offset < line.size() && character(offset) != '"')
                {
                    auto c = character(offset++);
                    if (c == '\\')
                    {
                        const Location escapeLocation{lineNumber, offset};
                        if (offset == line.size())
                            fail(location, "Unterminated string literal.");
                        c = character(offset++);
                        switch (c.unicode())
                        {
                        case 'n': c = '\n'; break;
                        case 'r': c = '\r'; break;
                        case 't': c = '\t'; break;
                        case '"':
                        case '\\': break;
                        default: fail(escapeLocation, "Unknown string escape.");
                        }
                    }
                    else if (c.isHighSurrogate() && character(offset).isLowSurrogate())
                    {
                        value += c;
                        c = character(offset++);
                    }
                    else if (c.isSurrogate())
                        fail({lineNumber, offset}, "Invalid Unicode in string literal.");
                    value += c;
                }
                if (offset == line.size())
                    fail(location, "Unterminated string literal.");
                ++offset;
                tokens.push_back({K::String, location, std::move(value)});
            }
            else
            {
                const auto pair = line.mid(start, 2);
                const auto twoCharacter = pair.size() == 2 ? punctuation.constFind(pair) : punctuation.cend();
                if (twoCharacter != punctuation.cend())
                {
                    ++offset;
                    tokens.push_back({*twoCharacter, location, pair});
                }
                else
                {
                    const auto singleCharacter = punctuation.constFind(QString(first));
                    if (singleCharacter == punctuation.cend())
                        fail(location, "Unexpected character.");
                    tokens.push_back({*singleCharacter, location, QString(first)});
                }
            }
        }
    }
    if (!tokens.empty())
        tokens.push_back({K::Newline, endOfLine});
    tokens.push_back({K::Eof, {lineNumber, 1}});
    return tokens;
}

struct Function;
using ExtensionTargets = QHash<int, const Function *>;

bool isExtensionType(Type type)
{
    return type == Type::Number || type == Type::String || type == Type::Boolean;
}


double hexadecimalNumber(const QString &text)
{
    // Keep the leading 53 bits and record the discarded bits for exact
    // ties-to-even rounding, including literals wider than a host integer.
    quint64 significand = 0;
    int bitCount = 0;
    bool roundBit = false;
    bool stickyBit = false;
    for (qsizetype i = 2; i < text.size(); ++i)
    {
        const auto c = text.at(i).toLower();
        const int digit = isDigit(c) ? c.unicode() - '0' : c.unicode() - 'a' + 10;
        for (int bit = 3; bit >= 0; --bit)
        {
            const bool set = (digit >> bit) & 1;
            if (bitCount == 0 && !set)
                continue;
            ++bitCount;
            if (bitCount <= 53)
                significand = (significand << 1) | set;
            else if (bitCount == 54)
                roundBit = set;
            else
                stickyBit |= set;
            if (bitCount > 1024)
                return std::numeric_limits<double>::infinity();
        }
    }
    if (roundBit && (stickyBit || (significand & 1)))
        ++significand;
    return std::ldexp(static_cast<double>(significand), qMax(0, bitCount - 53));
}

struct Binding
{
    int slot = -1;
    bool global = false;
    const Function *function = nullptr;
    const HostProperty *property = nullptr;
};

struct Expression
{
    enum class Kind { Literal, Name, Unary, Binary, When, Call, ExtensionCall, TypeTest, Index, Property };

    struct CallArgument
    {
        std::optional<Token> label;
        std::unique_ptr<Expression> value;
    };

    Kind kind;
    Token token;
    Value value;
    bool qualified = false;
    bool grouped = false;
    Description description;
    Binding binding;
    std::vector<std::unique_ptr<Expression>> children;
    std::unique_ptr<Expression> callee;
    std::vector<CallArgument> arguments;
    ExtensionTargets extensionTargets;
    Type testedType = Type::Untyped;
    int depth = 1;

    Expression(Kind kind, Token token) : kind(kind), token(std::move(token)) {}

    void includeDepth(const Expression &child)
    {
        depth = qMax(depth, child.depth + 1);
        if (depth > 64)
            fail(token.location, "Expression nesting limit exceeded.");
    }

    void append(std::unique_ptr<Expression> child)
    {
        includeDepth(*child);
        children.push_back(std::move(child));
    }
};

using Expr = std::unique_ptr<Expression>;
using E = Expression::Kind;

struct Statement;
using Block = std::vector<Statement>;

struct Function
{
    struct Parameter
    {
        Token name;
        Binding binding;
    };

    Token name;
    std::vector<Parameter> parameters;
    Block body;
    bool returnsValue = false;
    const HostFunction *host = nullptr;
    QList<Type> extensionTypes;
};

struct Statement
{
    Token token;
    Token name{K::Identifier, {}};
    Binding binding;
    Expr target;
    Expr expression;
    Expr condition;
    Expr step;
    Block body;
    std::vector<Statement> branches;
    std::unique_ptr<Function> function;

    explicit Statement(Token token) : token(std::move(token)) {}
};

// Prefix not binds at level 4 and unary minus at level 8.
int precedence(K kind)
{
    switch (kind)
    {
    case K::Or: return 1;
    case K::And: return 2;
    case K::Coalesce: return 3;
    case K::Equal: case K::NotEqual: case K::Less: case K::LessEqual:
    case K::Greater: case K::GreaterEqual: case K::Is: return 5;
    case K::Plus: case K::Minus: return 6;
    case K::Multiply: case K::Divide: case K::Remainder: return 7;
    default: return 0;
    }
}

std::optional<K> compoundOperator(K kind)
{
    switch (kind)
    {
    case K::AddAssign: return K::Plus;
    case K::SubtractAssign: return K::Minus;
    case K::MultiplyAssign: return K::Multiply;
    case K::DivideAssign: return K::Divide;
    case K::RemainderAssign: return K::Remainder;
    default: return {};
    }
}

class Parser
{
public:
    Parser(const std::vector<Token> &tokens, const QSet<QString> &roots) : tokens(tokens), roots(roots) {}

    Block parse()
    {
        auto script = block();
        expect(K::Eof, "Unexpected block terminator.");
        return script;
    }

private:
    const Token &peek(size_t lookahead = 0) const
    {
        return tokens[qMin(position + lookahead, tokens.size() - 1)];
    }

    Token take() { return tokens[position++]; }

    bool match(K kind)
    {
        if (peek().kind != kind)
            return false;
        ++position;
        return true;
    }

    Token expect(K kind, const QString &message)
    {
        if (peek().kind != kind)
            fail(peek().location, message);
        return take();
    }

    static Type parseTypeName(const Token &token)
    {
        if (token.kind == K::Function)
            return Type::Function;
        if (token.kind == K::Identifier)
        {
            if (token.text == "number")
                return Type::Number;
            if (token.text == "string")
                return Type::String;
            if (token.text == "boolean")
                return Type::Boolean;
            if (token.text == "collection")
                return Type::Collection;
        }
        fail(token.location, "Expected an associated type name.");
    }

    void newline() { expect(K::Newline, "Expected the end of the logical line."); }

    Block block()
    {
        // The implicit script body enters at depth zero.
        if (blockDepth > 64)
            fail(peek().location, "Block nesting limit exceeded.");
        QScopedValueRollback<int> depth(blockDepth, blockDepth + 1);
        Block result;
        while (peek().kind != K::Eof && peek().kind != K::Else && peek().kind != K::End)
        {
            result.push_back(statement());
            newline();
        }
        return result;
    }

    Statement statement()
    {
        Statement result(peek());
        switch (peek().kind)
        {
        case K::Var:
            take();
            result.name = expect(K::Identifier, "Expected a variable name.");
            if (match(K::Equal))
                result.expression = expression();
            break;
        case K::Return:
            take();
            if (peek().kind != K::Newline)
                result.expression = expression();
            break;
        case K::Break:
        case K::Continue:
            take();
            break;
        case K::If:
        {
            do
            {
                Statement branch(take());
                if (branch.token.kind == K::If || match(K::If))
                    branch.condition = expression();
                newline();
                branch.body = block();
                const bool finalElse = !branch.condition;
                result.branches.push_back(std::move(branch));
                if (finalElse)
                    break;
            } while (peek().kind == K::Else);
            expect(K::End, "Expected 'end' after conditional.");
            break;
        }
        case K::For:
            take();
            result.name = expect(K::Identifier, "Expected a loop variable name.");
            expect(K::Equal, "Expected '=' after loop variable.");
            result.expression = expression();
            expect(K::While, "Expected 'while' in counted loop.");
            result.condition = expression();
            if (match(K::Step))
                result.step = expression();
            newline();
            result.body = block();
            expect(K::End, "Expected 'end' after loop.");
            break;
        case K::Foreach:
        {
            take();
            result.name = expect(K::Identifier, "Expected a loop variable name.");
            expect(K::In, "Expected 'in' in collection loop.");
            result.expression = expression();
            newline();
            result.body = block();
            expect(K::End, "Expected 'end' after loop.");
            break;
        }
        case K::While:
            take();
            result.condition = expression();
            newline();
            result.body = block();
            expect(K::End, "Expected 'end' after loop.");
            break;
        case K::Function:
            take();
            result.function = std::make_unique<Function>();
            result.function->name = expect(K::Identifier, "Expected a function name.");
            expect(K::Open, "Expected '(' after function name.");
            if (peek().kind != K::Close)
            {
                do
                    result.function->parameters.push_back({expect(K::Identifier, "Expected a parameter name."), {}});
                while (match(K::Comma));
            }
            expect(K::Close, "Expected ')' after parameters.");
            if (peek().kind == K::Identifier && peek().text == "extends")
            {
                take();
                do
                {
                    const auto token = take();
                    const auto type = parseTypeName(token);
                    if (!isExtensionType(type))
                        fail(token.location, "An extension must extend number, string, or boolean.");
                    result.function->extensionTypes.append(type);
                } while (match(K::Comma));
            }
            newline();
            result.function->body = block();
            expect(K::End, "Expected 'end' after function.");
            break;
        default:
        {
            auto left = postfix();
            if (peek().kind == K::Equal || compoundOperator(peek().kind))
            {
                if (left->grouped || (left->kind != E::Name && left->kind != E::Index && left->kind != E::Property))
                    fail(left->token.location, "Expected an assignment target.");
                result.target = std::move(left);
                result.token = take();
                result.expression = expression();
            }
            else
            {
                if (left->kind != E::Call && left->kind != E::ExtensionCall)
                    fail(result.token.location, "Expected a statement or standalone function call.");
                result.expression = std::move(left);
            }
            break;
        }
        }
        return result;
    }

    Expr expression()
    {
        if (peek().kind != K::When)
            return operatorExpression();

        auto conditional = std::make_unique<Expression>(E::When, peek());
        while (match(K::When))
        {
            conditional->append(operatorExpression());
            expect(K::Then, "Expected 'then' in conditional expression.");
            conditional->append(operatorExpression());
        }
        expect(K::Else, "Expected 'else' in conditional expression.");
        conditional->append(operatorExpression());
        return conditional;
    }

    Expr operatorExpression(int minimum = 1)
    {
        // The initial expression parser call enters at depth zero.
        if (expressionDepth > 128)
            fail(peek().location, "Expression nesting limit exceeded.");
        QScopedValueRollback<int> depth(expressionDepth, expressionDepth + 1);

        Expr left;
        if ((minimum <= 4 && peek().kind == K::Not) || peek().kind == K::Minus)
        {
            left = std::make_unique<Expression>(E::Unary, take());
            left->append(operatorExpression(left->token.kind == K::Not ? 4 : 8));
        }
        else
            left = postfix();

        bool compared = false;
        for (int level = precedence(peek().kind); level >= minimum; level = precedence(peek().kind))
        {
            auto op = take();
            if (level == 5 && std::exchange(compared, true))
                fail(op.location, "Comparisons cannot be chained without parentheses.");
            if (op.kind == K::Is)
            {
                auto test = std::make_unique<Expression>(E::TypeTest, op);
                test->testedType = parseTypeName(take());
                if (precedence(peek().kind) > level)
                    fail(peek().location, "Group the type test before using it as an arithmetic operand.");
                test->append(std::move(left));
                left = std::move(test);
                continue;
            }

            auto binary = std::make_unique<Expression>(E::Binary, op);
            binary->append(std::move(left));
            binary->append(operatorExpression(level + (op.kind == K::Coalesce ? 0 : 1)));
            left = std::move(binary);
            if (level < 5)
                compared = false;
        }
        return left;
    }

    Expr postfix()
    {
        auto result = primary();
        while (true)
        {
            if (peek().kind == K::OpenIndex)
            {
                auto index = std::make_unique<Expression>(E::Index, take());
                index->append(std::move(result));
                index->append(expression());
                expect(K::CloseIndex, "Expected ']' after index.");
                result = std::move(index);
                continue;
            }
            if (match(K::Dot))
            {
                if (peek().kind == K::Identifier)
                {
                    const auto member = take();
                    expect(K::Open, "Expected '(' after extension name.");
                    result = parseCall(std::move(result), E::ExtensionCall, member);
                    continue;
                }
                auto property = std::make_unique<Expression>(E::Property, expect(K::Property, "Expected a collection property."));
                property->append(std::move(result));
                result = std::move(property);
                continue;
            }
            if (peek().kind != K::Open)
                break;
            result = parseCall(std::move(result), E::Call, take());
        }
        return result;
    }

    Expr parseCall(Expr target, E kind, Token token)
    {
        auto call = std::make_unique<Expression>(kind, std::move(token));
        call->includeDepth(*target);
        call->callee = std::move(target);
        if (peek().kind != K::Close)
        {
            do
            {
                std::optional<Token> label;
                if (peek().kind == K::Identifier && peek(1).kind == K::Colon)
                {
                    label = take();
                    take();
                }
                auto value = expression();
                call->includeDepth(*value);
                call->arguments.push_back({std::move(label), std::move(value)});
            } while (match(K::Comma));
        }
        expect(K::Close, "Expected ')' after arguments.");
        return call;
    }

    Expr primary()
    {
        auto token = take();
        switch (token.kind)
        {
        case K::Open:
        {
            auto result = expression();
            expect(K::Close, "Expected ')' after expression.");
            result->grouped = true;
            return result;
        }
        case K::Global:
        {
            expect(K::Dot, "Expected '.' after 'global'.");
            auto result = std::make_unique<Expression>(E::Name, expect(K::Identifier, "Expected a global name."));
            result->qualified = true;
            return result;
        }
        case K::Identifier:
            if (roots.contains(token.text))
            {
                while (match(K::Dot))
                {
                    if (peek().kind == K::Property)
                    {
                        token.text += '.' + take().text;
                        break;
                    }
                    token.text += '.' + expect(K::Identifier, "Expected a host namespace member.").text;
                }
            }
            return std::make_unique<Expression>(E::Name, token);
        case K::Number:
        case K::String:
        case K::Null:
        case K::True:
        case K::False:
        {
            auto result = std::make_unique<Expression>(E::Literal, token);
            if (token.kind == K::Number)
                result->value = Value::number(token.text.startsWith("0x", Qt::CaseInsensitive)
                    ? hexadecimalNumber(token.text) : token.text.toDouble());
            else if (token.kind == K::String)
                result->value = Value::string(token.text);
            else if (token.kind != K::Null)
                result->value = Value::boolean(token.kind == K::True);
            return result;
        }
        default:
            fail(token.location, "Expected an expression.");
        }
    }

    const std::vector<Token> &tokens;
    const QSet<QString> &roots;
    size_t position = 0;
    int blockDepth = 0;
    int expressionDepth = 0;
};

void checkCall(const Expression &call, const Function &function, bool needsValue)
{
    const auto location = call.token.location;
    const size_t receiverCount = call.kind == E::ExtensionCall ? 1 : 0;
    const auto expected = function.parameters.size() - receiverCount;
    if (call.arguments.size() != expected)
        fail(location, QString("'%1' expects %2 argument(s), got %3.")
            .arg(function.name.text).arg(expected).arg(call.arguments.size()));
    for (size_t i = 0; i < call.arguments.size(); ++i)
    {
        const auto &label = call.arguments[i].label;
        const auto &parameter = function.parameters[i + receiverCount].name.text;
        if (label && label->text != parameter)
            fail(label->location, QString("Expected argument label '%1'.").arg(parameter));
    }
    if (needsValue && !function.returnsValue)
        fail(location, QString("'%1' does not return a value.").arg(function.name.text));
}

const Accessors &collectionAccess(const CollectionDescription &description, const Expression &expression)
{
    if (expression.kind == E::Index)
        return description.index;
    const auto property = description.properties.constFind(expression.token.text);
    if (property == description.properties.cend())
        fail(expression.token.location, QString("Unknown collection property '%1'.").arg(expression.token.text));
    return *property;
}

void checkAccess(const Accessors &accessors, Location location, bool reads, bool writes)
{
    if (reads && !accessors.get)
        fail(location, "This access requires a getter.");
    if (writes && !accessors.set)
        fail(location, "This access requires a setter.");
}

class Validator
{
public:
    explicit Validator(const std::function<QString(const QString &)> &unknownBindingDiagnostic)
        : unknownBindingDiagnostic(unknownBindingDiagnostic) {}

    void validate(Block &script, const std::vector<Function> &hosts, const QList<HostProperty> &properties)
    {
        scopes.emplace_back();
        for (const auto &host : hosts)
        {
            registerName(host.name.text, false);
            if (!host.host->invoke && !host.host->invokeWithContext)
                fail({}, QString("Host function '%1' has no callback.").arg(host.name.text));

            QSet<QString> parameterNames;
            for (const auto &parameter : host.parameters)
            {
                const auto &name = parameter.name.text;
                if (!isIdentifier(name))
                    fail({}, QString("Invalid parameter name '%1' in host function '%2'.").arg(name, host.name.text));
                if (parameterNames.contains(name))
                    fail({}, QString("Duplicate parameter name '%1' in host function '%2'.").arg(name, host.name.text));
                parameterNames.insert(name);
            }
            registerExtensions(host);
            if (host.name.text.contains('.'))
                qualifiedHosts.insert(host.name.text, {-1, false, &host});
        }
        for (const auto &property : properties)
        {
            registerName(property.name, true);
            qualifiedHosts.insert(property.name, {-1, false, nullptr, &property});
        }
        for (const auto &host : hosts)
        {
            if (!host.name.text.contains('.'))
                declare(host.name, {-1, false, &host});
        }

        // Qualified global references may resolve before the declaration
        // executes. Ordinary lookup still introduces variables in source order.
        for (auto &statement : script)
        {
            if (statement.token.kind == K::Var)
            {
                statement.binding = {nextSlot++, true};
                globals.insert(statement.name.text, statement.binding);
            }
        }
        validateBlock(script);
    }

private:
    void registerExtensions(const Function &function)
    {
        if (function.extensionTypes.isEmpty())
            return;
        const auto &token = function.name;
        if (function.parameters.empty())
            fail(token.location, QString("Extension '%1' requires a receiver parameter.").arg(token.text));

        auto &targets = extensions[token.text.section('.', -1)];
        for (const auto type : function.extensionTypes)
        {
            if (!isExtensionType(type))
                fail(token.location, QString("Unsupported receiver type for extension '%1'.").arg(token.text));
            const auto key = static_cast<int>(type);
            if (targets.contains(key))
                fail(token.location, QString("Conflicting receiver type for extension '%1'.").arg(token.text));
            targets.insert(key, &function);
        }
    }

    void registerName(const QString &name, bool property)
    {
        auto parts = name.split('.');
        if (property)
        {
            if (parts.size() < 2 || !parts.back().startsWith('@'))
                fail({}, QString("Invalid host binding name '%1'.").arg(name));
            parts.back().remove(0, 1);
        }
        if (!std::all_of(parts.cbegin(), parts.cend(), isIdentifier))
            fail({}, QString("Invalid host binding name '%1'.").arg(name));
        const auto canonical = parts.join('.');
        if (registeredNames.contains(canonical))
            fail({}, QString("Duplicate host binding '%1'.").arg(name));
        registeredNames.insert(canonical);
        if (parts.size() > 1)
            namespaceRoots.insert(parts.front());
    }

    struct Symbol
    {
        Binding binding;
        const Function *owner;
    };

    static void classifyReturns(const Block &block, bool &bare, bool &valued)
    {
        for (const auto &statement : block)
        {
            if (statement.function)
                continue;
            if (statement.token.kind == K::Return)
            {
                if (statement.expression)
                    valued = true;
                else
                    bare = true;
            }
            classifyReturns(statement.body, bare, valued);
            for (const auto &branch : statement.branches)
                classifyReturns(branch.body, bare, valued);
        }
    }

    const Symbol *find(const QString &name) const
    {
        for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope)
        {
            const auto symbol = scope->constFind(name);
            // Function declarations cross lexical function boundaries, while
            // variables belong to a single script or function frame.
            if (symbol != scope->cend() && (symbol->binding.function || symbol->owner == function))
                return &symbol.value();
        }
        return nullptr;
    }

    void declare(const Token &name, Binding binding)
    {
        if (namespaceRoots.contains(name.text))
            fail(name.location, QString("'%1' is a registered host namespace.").arg(name.text));
        if (find(name.text))
            fail(name.location, QString("'%1' is already declared in this scope.").arg(name.text));
        scopes.back().insert(name.text, {binding, function});
    }

    Binding resolve(const Token &name, bool qualified) const
    {
        if (qualified)
        {
            const auto binding = globals.constFind(name.text);
            if (binding != globals.cend())
            {
                if (!function)
                {
                    const auto *visible = find(name.text);
                    if (!visible || !visible->binding.global)
                        fail(name.location, QString("Global variable '%1' is not declared yet.").arg(name.text));
                }
                return *binding;
            }
            fail(name.location, QString("Unknown global variable '%1'.").arg(name.text));
        }

        if (name.text.contains('.'))
        {
            const auto host = qualifiedHosts.constFind(name.text);
            if (host != qualifiedHosts.cend())
                return *host;
            if (unknownBindingDiagnostic)
            {
                const auto message = unknownBindingDiagnostic(name.text);
                if (!message.isEmpty())
                    fail(name.location, message);
            }
            fail(name.location, QString("Unknown host binding '%1'.").arg(name.text));
        }
        if (namespaceRoots.contains(name.text))
            fail(name.location, QString("Host namespace '%1' has no value.").arg(name.text));
        if (const auto *symbol = find(name.text))
            return symbol->binding;
        fail(name.location, QString("'%1' is not declared here.").arg(name.text));
    }

    void validateExpression(Expression &expression, bool needsValue = true, bool writes = false, bool reads = true)
    {
        if (expression.kind == E::Name)
            expression.binding = resolve(expression.token, expression.qualified);

        for (auto &child : expression.children)
            validateExpression(*child);

        const Accessors *accessors = nullptr;
        if (expression.kind == E::Call || expression.kind == E::ExtensionCall)
        {
            auto &target = *expression.callee;
            validateExpression(target);
            for (auto &argument : expression.arguments)
                validateExpression(*argument.value);
            if (expression.kind == E::ExtensionCall)
            {
                expression.extensionTargets = extensions.value(expression.token.text);
                if (expression.extensionTargets.isEmpty())
                    fail(expression.token.location, QString("Unknown extension '%1'.").arg(expression.token.text));
            }
            else if (target.kind == E::Name && target.binding.function)
            {
                const auto &function = *target.binding.function;
                checkCall(expression, function, needsValue);
                if (function.host)
                    expression.description = function.host->resultDescription;
            }
        }
        else if (expression.binding.property)
            accessors = &expression.binding.property->accessors;
        else if (expression.kind == E::Index || expression.kind == E::Property)
        {
            if (const auto &description = expression.children.front()->description)
                accessors = &collectionAccess(*description, expression);
        }

        if (accessors)
        {
            checkAccess(*accessors, expression.token.location, reads, writes);
            if (reads)
                expression.description = accessors->resultDescription;
        }
        if (writes && expression.binding.function)
            fail(expression.token.location, "Cannot assign to a function declaration.");
    }

    void validateBlock(Block &block, Function *declaration = nullptr)
    {
        scopes.emplace_back();
        for (auto &statement : block)
        {
            if (!statement.function)
                continue;
            auto &nested = *statement.function;
            bool bare = false;
            classifyReturns(nested.body, bare, nested.returnsValue);
            if (bare && nested.returnsValue)
                fail(nested.name.location, "A function cannot mix bare and value returns.");
            declare(nested.name, {-1, false, &nested});
            registerExtensions(nested);
        }
        if (declaration)
        {
            for (auto &parameter : declaration->parameters)
            {
                parameter.binding = {nextSlot++};
                declare(parameter.name, parameter.binding);
            }
        }
        for (auto &statement : block)
            validateStatement(statement);
        for (const auto &statement : block)
        {
            if (!statement.function || statement.function->extensionTypes.isEmpty())
                continue;
            auto &targets = extensions[statement.function->name.text];
            for (const auto type : statement.function->extensionTypes)
                targets.remove(static_cast<int>(type));
        }
        scopes.pop_back();
    }

    void validateStatement(Statement &statement)
    {
        switch (statement.token.kind)
        {
        case K::Var:
            if (statement.expression)
                validateExpression(*statement.expression);
            if (!statement.binding.global)
                statement.binding = {nextSlot++};
            declare(statement.name, statement.binding);
            return;
        case K::Equal:
        case K::AddAssign:
        case K::SubtractAssign:
        case K::MultiplyAssign:
        case K::DivideAssign:
        case K::RemainderAssign:
            validateExpression(*statement.target, true, true, statement.token.kind != K::Equal);
            validateExpression(*statement.expression);
            return;
        case K::Return:
            if (statement.expression)
            {
                if (!function)
                    fail(statement.token.location, "A script-level return cannot return a value.");
                validateExpression(*statement.expression);
            }
            return;
        case K::Break:
        case K::Continue:
            if (!loopDepth)
                fail(statement.token.location, "Loop control requires an enclosing loop.");
            return;
        case K::If:
            for (auto &branch : statement.branches)
            {
                if (branch.condition)
                    validateExpression(*branch.condition);
                validateBlock(branch.body);
            }
            return;
        case K::For:
        case K::Foreach:
        case K::While:
        {
            QScopedValueRollback<int> depth(loopDepth, loopDepth + 1);
            scopes.emplace_back();
            if (statement.expression)
            {
                validateExpression(*statement.expression);
                statement.binding = {nextSlot++};
                declare(statement.name, statement.binding);
            }
            if (statement.token.kind == K::Foreach)
            {
                const auto &description = statement.expression->description;
                if (description && !description->enumerate)
                    fail(statement.expression->token.location, "Collection does not support enumeration.");
            }
            else
                validateExpression(*statement.condition);
            if (statement.step)
                validateExpression(*statement.step);
            validateBlock(statement.body);
            scopes.pop_back();
            return;
        }
        case K::Function:
        {
            QScopedValueRollback<const Function *> owner(function, statement.function.get());
            QScopedValueRollback<int> depth(loopDepth, 0);
            validateBlock(statement.function->body, statement.function.get());
            return;
        }
        default:
            validateExpression(*statement.expression, false);
        }
    }

    const std::function<QString(const QString &)> &unknownBindingDiagnostic;
    std::vector<QHash<QString, Symbol>> scopes;
    QHash<QString, Binding> globals;
    QSet<QString> namespaceRoots;
    QSet<QString> registeredNames;
    QHash<QString, Binding> qualifiedHosts;
    QHash<QString, ExtensionTargets> extensions;
    const Function *function = nullptr;
    int loopDepth = 0;
    int nextSlot = 0;
};

Value replaceValue(const Value &previous, Value incoming, Location location)
{
    if (previous.type() == Type::Untyped)
        return incoming;
    if (incoming.type() == Type::Untyped)
        return Value::null(previous.type());
    if (previous.type() != incoming.type())
        fail(location, "Incompatible types.");
    return incoming;
}

double number(const Value &value, Location location)
{
    if (const auto *result = value.getIf<double>())
        return *result;
    fail(location, "Expected a non-null number.");
}

bool boolean(const Value &value, Location location)
{
    if (const auto *result = value.getIf<bool>())
        return *result;
    fail(location, "Expected a non-null boolean.");
}

Value binaryOperation(K op, const Value &left, const Value &right, Location location)
{
    if (op == K::Equal || op == K::NotEqual)
    {
        if (left.type() != right.type() && left.type() != Type::Untyped && right.type() != Type::Untyped)
            fail(location, "Cannot compare incompatible types.");
        const bool equal = left.hasSamePayload(right);
        return Value::boolean(op == K::Equal ? equal : !equal);
    }

    if (op == K::Plus)
    {
        if (!left.isNull() && !right.isNull() && left.type() == right.type())
        {
            if (left.type() == Type::Number)
                return Value::number(*left.getIf<double>() + *right.getIf<double>());
            if (left.type() == Type::String)
            {
                const auto &first = *left.getIf<QString>();
                const auto &second = *right.getIf<QString>();
                if (first.size() > 1024 * 1024 - second.size())
                    fail(location, "String length limit exceeded.");
                return Value::string(first + second);
            }
        }
        fail(location, "The + operator requires two non-null numbers or two non-null strings.");
    }

    const auto a = number(left, location);
    const auto b = number(right, location);
    switch (op)
    {
    case K::Minus: return Value::number(a - b);
    case K::Multiply: return Value::number(a * b);
    case K::Divide: return b == 0 ? Value::null(Type::Number) : Value::number(a / b);
    case K::Remainder: return b == 0 ? Value::null(Type::Number) : Value::number(std::fmod(a, b));
    case K::Less: return Value::boolean(a < b);
    case K::LessEqual: return Value::boolean(a <= b);
    case K::Greater: return Value::boolean(a > b);
    case K::GreaterEqual: return Value::boolean(a >= b);
    default: Q_UNREACHABLE();
    }
}

}

struct HostCallContext::State
{
    Interpreter *interpreter = nullptr;
    QThread *const thread = QThread::currentThread();
};

class Interpreter
{
public:
    void execute(const Block &script)
    {
        contextState = std::make_shared<HostCallContext::State>();
        contextState->interpreter = this;
        const auto invalidateContext = qScopeGuard([this] { contextState->interpreter = nullptr; });
        Frame frame;
        executeBlock(script, frame);
    }

    Value invokeFromHost(const Value &target, const QList<Value> &arguments, QString &error)
    {
        error.clear();
        const auto location = currentHostCallLocation;
        try
        {
            tick(location);
            QScopedValueRollback<int> evalDepth(evaluationDepth, evaluationDepth + 1);
            if (hostReentryDepth >= maxHostReentryDepth)
                fail(location, QString("Host callback re-entry depth limit exceeded (%1).").arg(maxHostReentryDepth));
            QScopedValueRollback<int> reentry(hostReentryDepth, hostReentryDepth + 1);

            const auto *reference = target.getIf<std::shared_ptr<const FunctionReference>>();
            const Function *bound = reference ? functions.value(reference->get()) : nullptr;
            if (!bound)
                fail(location, "Expected a non-null function reference from this execution.");
            if (arguments.size() != static_cast<qsizetype>(bound->parameters.size()))
                fail(location, QString("'%1' expects %2 argument(s), got %3.")
                    .arg(bound->name.text).arg(bound->parameters.size()).arg(arguments.size()));
            return invokeBound(*bound, arguments, location);
        }
        catch (const Diagnostic &diagnostic)
        {
            error = QString("Line %1, column %2: %3")
                .arg(diagnostic.location.line).arg(diagnostic.location.column).arg(diagnostic.message);
            return {};
        }
    }

private:
    static constexpr int maxCallDepth = 256;
    static constexpr int maxHostReentryDepth = 64;

    // This tree-walking evaluator also uses the native stack for nested
    // statements and expressions. Keep that protection separate from the
    // language's function-call limit, with room for expressions in callers.
    static constexpr int maxEvaluationDepth = 1536;

    using Frame = QHash<int, Value>;
    enum class Flow { Next, Break, Continue, Return };

    struct Result
    {
        Flow flow = Flow::Next;
        Value value{};
    };

    void tick(Location location)
    {
        // Commands run on the GUI thread. Bound work even when a script
        // never exits a loop or keeps concatenating strings.
        if (--stepsRemaining < 0)
            fail(location, "Script execution limit exceeded.");
        if (evaluationDepth >= maxEvaluationDepth)
            fail(location, "Script evaluation nesting limit exceeded.");
    }

    Value read(Frame &frame, Binding binding, const Token &name)
    {
        if (binding.function)
        {
            auto &reference = functionReferences[binding.function];
            if (!reference)
            {
                reference = std::make_shared<FunctionReference>();
                functions.insert(reference.get(), binding.function);
            }
            return Value::function(reference);
        }
        const auto &values = binding.global ? globals : frame;
        const auto value = values.constFind(binding.slot);
        if (value == values.cend())
            fail(name.location, QString("Global variable '%1' has not been initialized.").arg(name.text));
        return *value;
    }

    void write(Frame &frame, Binding binding, const Token &name, Value value)
    {
        const auto previous = read(frame, binding, name);
        auto &values = binding.global ? globals : frame;
        values.insert(binding.slot, replaceValue(previous, std::move(value), name.location));
    }

    struct Access
    {
        const Accessors *accessors;
        std::shared_ptr<const Collection> collection;
        Value key;
    };

    static std::shared_ptr<const Collection> requireCollection(const Value &value, Location location)
    {
        if (const auto *collection = value.getIf<std::shared_ptr<const Collection>>();
            value.type() == Type::Collection && collection && *collection && (*collection)->description)
            return *collection;
        fail(location, "Expected a non-null collection reference.");
    }

    static Value checkResult(Value value, const Description &description, Location location)
    {
        if (description && !(value.isNull() && value.type() == Type::Collection)
            && requireCollection(value, location)->description != description)
            fail(location, "Host returned a collection with a different description.");
        return value;
    }

    Access resolveAccess(const Expression &expression, Frame &frame, bool reads, bool writes)
    {
        const auto location = expression.token.location;
        if (expression.binding.property)
        {
            const auto &accessors = expression.binding.property->accessors;
            checkAccess(accessors, location, reads, writes);
            return {&accessors, {}, {}};
        }

        auto collection = requireCollection(evaluate(*expression.children.front(), frame), location);
        const auto &accessors = collectionAccess(*collection->description, expression);
        checkAccess(accessors, location, reads, writes);
        auto key = expression.kind == E::Index ? evaluate(*expression.children[1], frame) : Value{};
        return {&accessors, std::move(collection), std::move(key)};
    }

    static Value get(const Access &access, Location location)
    {
        QString error;
        auto value = access.accessors->get(access.collection.get(), access.key, error);
        if (!error.isEmpty())
            fail(location, error);
        return checkResult(std::move(value), access.accessors->resultDescription, location);
    }

    void assign(const Statement &statement, Frame &frame)
    {
        const auto &target = *statement.target;
        const auto op = compoundOperator(statement.token.kind);
        const auto location = target.token.location;
        if (target.kind == E::Name && !target.binding.property)
        {
            // A global must already exist before the right-hand side can run.
            const auto left = (op || target.binding.global) ? read(frame, target.binding, target.token) : Value{};
            auto right = evaluate(*statement.expression, frame);
            if (op)
                right = binaryOperation(*op, left, right, statement.token.location);
            write(frame, target.binding, target.token, std::move(right));
            return;
        }

        const auto access = resolveAccess(target, frame, op.has_value(), true);
        const auto left = op ? get(access, location) : Value{};
        auto right = evaluate(*statement.expression, frame);
        if (op)
            right = binaryOperation(*op, left, right, statement.token.location);
        QString error;
        access.accessors->set(access.collection.get(), access.key, right, error);
        if (!error.isEmpty())
            fail(location, error);
    }

    Value evaluate(const Expression &expression, Frame &frame, bool needsValue = true)
    {
        const auto location = expression.token.location;
        tick(location);
        QScopedValueRollback<int> depth(evaluationDepth, evaluationDepth + 1);
        const auto &children = expression.children;
        const auto op = expression.token.kind;
        switch (expression.kind)
        {
        case E::Literal:
            return expression.value;
        case E::Name:
            if (!expression.binding.property)
                return read(frame, expression.binding, expression.token);
            [[fallthrough]];
        case E::Index:
        case E::Property:
            return get(resolveAccess(expression, frame, true, false), location);
        case E::Unary:
        {
            const auto value = evaluate(*children[0], frame);
            return op == K::Minus ? Value::number(-number(value, location))
                : Value::boolean(!boolean(value, location));
        }
        case E::Binary:
        {
            auto left = evaluate(*children[0], frame);
            if (op == K::Coalesce)
            {
                if (!left.isNull())
                    return left;
                return replaceValue(left, evaluate(*children[1], frame), location);
            }
            if (op == K::And || op == K::Or)
            {
                const auto test = boolean(left, location);
                if (test == (op == K::Or))
                    return left;
                return Value::boolean(boolean(evaluate(*children[1], frame), location));
            }
            const auto right = evaluate(*children[1], frame);
            return binaryOperation(op, left, right, location);
        }
        case E::When:
            for (size_t i = 0; i + 1 < children.size(); i += 2)
            {
                if (condition(*children[i], frame))
                    return evaluate(*children[i + 1], frame);
            }
            return evaluate(*children.back(), frame);
        case E::TypeTest:
            return Value::boolean(evaluate(*children[0], frame).type() == expression.testedType);
        case E::Call:
        case E::ExtensionCall:
            return call(expression, frame, needsValue);
        }
        Q_UNREACHABLE();
    }

    bool condition(const Expression &expression, Frame &frame)
    {
        return boolean(evaluate(expression, frame), expression.token.location);
    }

    Value call(const Expression &expression, Frame &frame, bool needsValue)
    {
        const auto location = expression.token.location;
        const auto target = evaluate(*expression.callee, frame);
        const bool extension = expression.kind == E::ExtensionCall;
        const Function *bound;
        if (extension)
        {
            bound = expression.extensionTargets.value(static_cast<int>(target.type()));
            if (!bound)
                fail(location, QString("Extension '%1' does not support this receiver type.").arg(expression.token.text));
        }
        else
        {
            const auto *reference = target.getIf<std::shared_ptr<const FunctionReference>>();
            bound = reference ? functions.value(reference->get()) : nullptr;
            if (!bound)
                fail(location, "Expected a non-null function reference from this execution.");
        }
        const auto &function = *bound;
        checkCall(expression, function, needsValue);

        QList<Value> arguments;
        arguments.reserve(expression.arguments.size() + (extension ? 1 : 0));
        if (extension)
            arguments.append(target);
        for (const auto &argument : expression.arguments)
            arguments.append(evaluate(*argument.value, frame));

        return invokeBound(function, arguments, location);
    }

    Value invokeBound(const Function &function, const QList<Value> &arguments, Location location)
    {
        if (function.host)
        {
            QScopedValueRollback<Location> savedLocation(currentHostCallLocation, location);
            QString error;
            auto result = function.host->invokeWithContext
                ? function.host->invokeWithContext(arguments, HostCallContext(contextState), error)
                : function.host->invoke(arguments, error);
            if (!error.isEmpty())
                fail(location, error);
            return function.returnsValue
                ? checkResult(std::move(result), function.host->resultDescription, location) : Value{};
        }

        if (callDepth >= maxCallDepth)
            fail(location, QString("Script call depth limit exceeded (%1).").arg(maxCallDepth));
        QScopedValueRollback<int> depth(callDepth, callDepth + 1);
        Frame locals;
        for (qsizetype i = 0; i < arguments.size(); ++i)
            locals.insert(function.parameters[i].binding.slot, arguments.at(i));

        const auto result = executeBlock(function.body, locals);
        if (function.returnsValue && result.flow != Flow::Return)
            fail(location, QString("'%1' reached its end without returning a value.").arg(function.name.text));
        return result.value;
    }

    Result executeBlock(const Block &block, Frame &frame)
    {
        Result result;
        auto executed = block.cbegin();
        while (executed != block.cend() && result.flow == Flow::Next)
            result = executeStatement(*executed++, frame);

        for (auto statement = block.cbegin(); statement != executed; ++statement)
        {
            if (statement->token.kind == K::Var && !statement->binding.global)
                frame.remove(statement->binding.slot);
        }
        return result;
    }

    Result executeStatement(const Statement &statement, Frame &frame)
    {
        const auto location = statement.token.location;
        tick(location);
        QScopedValueRollback<int> depth(evaluationDepth, evaluationDepth + 1);
        switch (statement.token.kind)
        {
        case K::Var:
        {
            auto value = statement.expression ? evaluate(*statement.expression, frame) : Value{};
            auto &values = statement.binding.global ? globals : frame;
            values.insert(statement.binding.slot, std::move(value));
            return {};
        }
        case K::Equal:
        case K::AddAssign:
        case K::SubtractAssign:
        case K::MultiplyAssign:
        case K::DivideAssign:
        case K::RemainderAssign:
            assign(statement, frame);
            return {};
        case K::If:
            for (const auto &branch : statement.branches)
            {
                if (!branch.condition || condition(*branch.condition, frame))
                    return executeBlock(branch.body, frame);
            }
            return {};
        case K::For:
        case K::While:
            return executeLoop(statement, frame);
        case K::Foreach:
            return executeForeach(statement, frame);
        case K::Break:
            return {Flow::Break};
        case K::Continue:
            return {Flow::Continue};
        case K::Return:
            return {Flow::Return, statement.expression ? evaluate(*statement.expression, frame) : Value{}};
        case K::Function:
            return {};
        default:
            evaluate(*statement.expression, frame, false);
            return {};
        }
    }

    Result executeLoop(const Statement &statement, Frame &frame)
    {
        const bool counted = statement.token.kind == K::For;
        if (counted)
        {
            const auto initial = evaluate(*statement.expression, frame);
            number(initial, statement.expression->token.location);
            frame.insert(statement.binding.slot, initial);
        }
        while (condition(*statement.condition, frame))
        {
            auto result = executeBlock(statement.body, frame);
            if (result.flow == Flow::Break)
                break;
            if (result.flow == Flow::Return)
                return result;
            if (counted)
            {
                const auto left = read(frame, statement.binding, statement.name);
                const auto step = statement.step ? evaluate(*statement.step, frame) : Value::number(1);
                number(step, statement.step ? statement.step->token.location : statement.token.location);
                const auto updated = binaryOperation(K::Plus, left, step, statement.token.location);
                write(frame, statement.binding, statement.name, updated);
            }
        }
        if (counted)
            frame.remove(statement.binding.slot);
        return {};
    }

    Result executeForeach(const Statement &statement, Frame &frame)
    {
        const auto location = statement.expression->token.location;
        const auto collection = requireCollection(evaluate(*statement.expression, frame), location);
        const auto &enumerate = collection->description->enumerate;
        if (!enumerate)
            fail(location, "Collection does not support enumeration.");
        QString error;
        const auto next = enumerate(*collection, error);
        if (!error.isEmpty() || !next)
            fail(location, error.isEmpty() ? QStringLiteral("Host did not supply an enumerator.") : error);

        while (true)
        {
            tick(location);
            auto item = next(error);
            if (!error.isEmpty())
                fail(location, error);
            if (!item)
                return {};
            frame.insert(statement.binding.slot, std::move(*item));
            auto result = executeBlock(statement.body, frame);
            frame.remove(statement.binding.slot);
            if (result.flow == Flow::Break)
                return {};
            if (result.flow == Flow::Return)
                return result;
        }
    }

    QHash<const Function *, std::shared_ptr<const FunctionReference>> functionReferences;
    QHash<const FunctionReference *, const Function *> functions;
    Frame globals;
    std::shared_ptr<HostCallContext::State> contextState;
    Location currentHostCallLocation;
    int callDepth = 0;
    int hostReentryDepth = 0;
    int evaluationDepth = 0;
    int stepsRemaining = 100000;
};

Value HostCallContext::invoke(const Value &function, const QList<Value> &arguments, QString &error) const
{
    if (!state)
    {
        error = QStringLiteral("Cannot invoke a function reference after script execution has ended.");
        return {};
    }
    if (QThread::currentThread() != state->thread)
    {
        error = QStringLiteral("HostCallContext::invoke() must be called on the thread executing SimpScript::run().");
        return {};
    }
    if (!state->interpreter)
    {
        error = QStringLiteral("Cannot invoke a function reference after script execution has ended.");
        return {};
    }
    return state->interpreter->invokeFromHost(function, arguments, error);
}

bool isKeyword(const QString &word)
{
    return keywords.contains(word);
}

Value Value::number(double value)
{
    if (!std::isfinite(value))
        return null(Type::Number);
    return {Type::Number, value};
}

Value Value::fromScalar(const QVariant &value)
{
    switch (value.userType())
    {
    case QMetaType::Bool: return boolean(value.toBool());
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::Long:
    case QMetaType::ULong:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Float:
    case QMetaType::Double: return number(value.toDouble());
    case QMetaType::QString: return string(value.toString());
    default: return {};
    }
}

QVariant Value::toScalar() const
{
    if (const auto *string = std::get_if<QString>(&data))
        return *string;
    if (const auto *numeric = std::get_if<double>(&data))
        return *numeric;
    if (const auto *flag = std::get_if<bool>(&data))
        return *flag;
    return {};
}

QString run(const QString &source, const QList<HostFunction> &hostFunctions,
    const QList<HostProperty> &hostProperties,
    const std::function<QString(const QString &)> &unknownBindingDiagnostic)
{
    try
    {
        if (source.size() > maxSourceLength)
            fail({}, "Script length limit exceeded.");
        const auto tokens = lex(source);
        QSet<QString> roots;
        for (const auto &function : hostFunctions)
        {
            if (function.name.contains('.'))
                roots.insert(function.name.section('.', 0, 0));
        }
        for (const auto &property : hostProperties)
        {
            if (property.name.contains('.'))
                roots.insert(property.name.section('.', 0, 0));
        }
        auto script = Parser(tokens, roots).parse();

        std::vector<Function> hosts;
        hosts.reserve(hostFunctions.size());
        for (const auto &binding : hostFunctions)
        {
            Function function;
            function.name = {K::Identifier, {}, binding.name};
            function.host = &binding;
            function.extensionTypes = binding.extensionTypes;
            function.returnsValue = binding.returnsValue;
            for (const auto &parameter : binding.parameters)
                function.parameters.push_back({{K::Identifier, {}, parameter}, {}});
            hosts.push_back(std::move(function));
        }

        Validator(unknownBindingDiagnostic).validate(script, hosts, hostProperties);
        Interpreter().execute(script);
        return {};
    }
    catch (const Diagnostic &error)
    {
        return QString("Line %1, column %2: %3")
            .arg(error.location.line).arg(error.location.column).arg(error.message);
    }
}
}
