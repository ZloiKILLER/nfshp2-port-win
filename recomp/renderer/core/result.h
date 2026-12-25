// A value or the reason there is none. No library throws across its own border.
#pragma once
#include <string>
#include <utility>
#include <variant>

namespace core {

struct Error {
    std::string text;
};

template <class T>
class [[nodiscard]] Result {
public:
    Result(T value) : state_(std::in_place_index<0>, std::move(value)) {}
    Result(Error error) : state_(std::in_place_index<1>, std::move(error)) {}

    bool ok() const { return state_.index() == 0; }
    explicit operator bool() const { return ok(); }

    T &value() { return *std::get_if<0>(&state_); }                 // only after ok()
    const T &value() const { return *std::get_if<0>(&state_); }
    T &operator*() { return value(); }
    const T &operator*() const { return value(); }
    T *operator->() { return &value(); }
    const T *operator->() const { return &value(); }

    const std::string &error() const                                 // empty when ok()
    {
        static const std::string none;
        const Error *e = std::get_if<1>(&state_);
        return e ? e->text : none;
    }

private:
    std::variant<T, Error> state_;
};

} // namespace core
