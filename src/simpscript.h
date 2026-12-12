#ifndef SIMPSCRIPT_H
#define SIMPSCRIPT_H

#include <QStringList>
#include <QVariant>

#include <functional>
#include <QHash>
#include <memory>
#include <optional>
#include <utility>
#include <variant>

namespace SimpScript
{
constexpr qsizetype maxSourceLength = 1024 * 1024;

enum class Type { Untyped, Number, String, Boolean, Function, Collection };

class FunctionReference;
class HostCallContext;
class Interpreter;
struct Collection;
struct CollectionDescription;
using Description = std::shared_ptr<const CollectionDescription>;

class Value
{
public:
    Value() = default;
    // Copying the shared payload keeps source values valid when passed onward.
    Value(const Value &) = default;
    Value &operator=(const Value &) = default;

    Type type() const { return associatedType; }
    bool isNull() const { return std::holds_alternative<std::monostate>(data); }

    template<typename T>
    const T *getIf() const { return std::get_if<T>(&data); }

    bool hasSamePayload(const Value &other) const { return data == other.data; }

    static Value null(Type type = Type::Untyped) { return {type, {}}; }
    static Value number(double value);
    static Value boolean(bool value) { return {Type::Boolean, value}; }
    // Hosts must supply well-formed UTF-16 here and in string variants passed to fromScalar().
    static Value string(QString value) { return {Type::String, std::move(value)}; }
    static Value collection(std::shared_ptr<const Collection> value)
    {
        return value ? Value{Type::Collection, std::move(value)} : null(Type::Collection);
    }
    // A retained function reference is opaque and callable only in its originating execution.
    static Value function(std::shared_ptr<const FunctionReference> value)
    {
        return value ? Value{Type::Function, std::move(value)} : null(Type::Function);
    }
    static Value fromScalar(const QVariant &value);
    QVariant toScalar() const;

private:
    using Payload = std::variant<std::monostate, double, QString, bool,
        std::shared_ptr<const FunctionReference>, std::shared_ptr<const Collection>>;

    Value(Type type, Payload payload) : associatedType(type), data(std::move(payload)) {}

    Type associatedType = Type::Untyped;
    Payload data;
};

// Named host properties have no collection receiver. Named properties have
// no key. A callback reports failure by setting error.
using Getter = std::function<Value(const Collection *, const Value &key, QString &error)>;
using Setter = std::function<void(const Collection *, const Value &key, const Value &value, QString &error)>;

struct Accessors
{
    Getter get;
    Setter set;
    Description resultDescription;
};

// Each call to enumerate creates a cursor. An empty optional ends iteration;
// a present Value can itself be null. A nonempty error takes precedence.
using Enumerator = std::function<std::optional<Value>(QString &error)>;

struct CollectionDescription
{
    // Register immutable descriptions. Shared pointer identity distinguishes
    // registrations, even when they expose identical operations.
    Accessors index;
    QHash<QString, Accessors> properties; // Keys include the @ marker.
    std::function<Enumerator(const Collection &, QString &error)> enumerate;
};

struct Collection
{
    // Every collection must have a non-null description.
    const Description description;
    // Optional host-owned state shared by all copies of this reference.
    const std::shared_ptr<void> state;
};

struct HostProperty
{
    QString name;
    Accessors accessors;
};

// Context passed to host functions that invoke script or host function
// references synchronously during the current script execution.
// Must only be invoked on the thread executing SimpScript::run().
// Safe to retain beyond the execution; calling invoke() after run() finishes
// or from another thread reports an error via `error` rather than racing or
// dereferencing freed state.
class HostCallContext
{
public:
    HostCallContext() = default;

    Value invoke(const Value &function, const QList<Value> &arguments, QString &error) const;

private:
    friend class Interpreter;
    struct State;
    explicit HostCallContext(std::shared_ptr<State> state) : state(std::move(state)) {}

    std::shared_ptr<State> state;
};

struct HostFunction
{
    QString name;
    QStringList parameters;
    std::function<Value(const QList<Value> &, QString &error)> invoke;
    bool returnsValue = false;
    Description resultDescription = {};
    // An empty list registers only the ordinary call form.
    QList<Type> extensionTypes = {};
    // Optional callback receiving a HostCallContext for synchronous host-to-script
    // or host-to-host invocation. Takes precedence over invoke when set.
    std::function<Value(const QList<Value> &, const HostCallContext &, QString &error)> invokeWithContext = {};
};

bool isKeyword(const QString &word);

// Validate the complete script before running it. Returns an empty string on
// success, or the first diagnostic with its physical source location.
// Host function and property lists are borrowed and must remain alive and
// unchanged until run() returns, including during calls into host code.
QString run(const QString &source, const QList<HostFunction> &hostFunctions,
    const QList<HostProperty> &hostProperties = {},
    const std::function<QString(const QString &)> &unknownBindingDiagnostic = {});
}

#endif // SIMPSCRIPT_H
