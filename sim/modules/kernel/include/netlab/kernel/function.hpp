#pragma once
// Move-only callable wrapper used for kernel callables and module handlers.
//
// std::move_only_function is used when the standard library provides it; otherwise a small
// type-erased fallback with identical surface (construct from any callable, move, compare/
// assign nullptr, explicit bool, call). Both allow move-only captures such as unique_ptr
// payloads. Copyable callables (every existing call site) continue to work unchanged.
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <version>

namespace netlab::kernel {

namespace detail {

template <class Sig>
class MoveOnlyFunctionImpl;

template <class R, class... Args>
class MoveOnlyFunctionImpl<R(Args...)> {
    struct Concept {
        virtual ~Concept() = default;
        virtual R call(Args&&... a) = 0;
    };
    template <class F>
    struct Model final : Concept {
        F f;
        template <class G>
        explicit Model(G&& g) : f(std::forward<G>(g)) {}
        R call(Args&&... a) override { return std::invoke(f, std::forward<Args>(a)...); }
    };

public:
    MoveOnlyFunctionImpl() noexcept = default;
    MoveOnlyFunctionImpl(std::nullptr_t) noexcept {}
    template <class F>
        requires(!std::is_same_v<std::remove_cvref_t<F>, MoveOnlyFunctionImpl> &&
                 !std::is_same_v<std::remove_cvref_t<F>, std::nullptr_t> &&
                 std::is_invocable_r_v<R, std::decay_t<F>&, Args...>)
    MoveOnlyFunctionImpl(F&& f) : p_(std::make_unique<Model<std::decay_t<F>>>(std::forward<F>(f))) {}
    MoveOnlyFunctionImpl(MoveOnlyFunctionImpl&&) noexcept = default;
    MoveOnlyFunctionImpl& operator=(MoveOnlyFunctionImpl&&) noexcept = default;
    MoveOnlyFunctionImpl(const MoveOnlyFunctionImpl&) = delete;
    MoveOnlyFunctionImpl& operator=(const MoveOnlyFunctionImpl&) = delete;
    MoveOnlyFunctionImpl& operator=(std::nullptr_t) noexcept {
        p_.reset();
        return *this;
    }
    ~MoveOnlyFunctionImpl() = default;

    explicit operator bool() const noexcept { return p_ != nullptr; }
    friend bool operator==(const MoveOnlyFunctionImpl& f, std::nullptr_t) noexcept { return !f.p_; }
    void swap(MoveOnlyFunctionImpl& o) noexcept { p_.swap(o.p_); }

    // Precondition: non-empty (like std::move_only_function).
    R operator()(Args... a) { return p_->call(std::forward<Args>(a)...); }

private:
    std::unique_ptr<Concept> p_;
};

}  // namespace detail

#if defined(__cpp_lib_move_only_function) && __cpp_lib_move_only_function >= 202110L
template <class Sig>
using MoveOnlyFunction = std::move_only_function<Sig>;
inline constexpr bool kStdMoveOnlyFunction = true;
#else
template <class Sig>
using MoveOnlyFunction = detail::MoveOnlyFunctionImpl<Sig>;
inline constexpr bool kStdMoveOnlyFunction = false;
#endif

}  // namespace netlab::kernel
