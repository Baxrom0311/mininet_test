#pragma once
// Function<R(Args...)>: a small move-only type-erased callable used for kernel callbacks
// (Callable, Handler). Unlike std::function it accepts move-only captures (unique_ptr, moved
// Messages, ...). Targets up to kInlineBytes with nothrow moves live inline; larger ones are
// heap-allocated. It is deliberately independent of std::move_only_function so that both
// toolchains (libstdc++, libc++) behave identically.
//
// Semantics mirror std::move_only_function<R(Args...)>: not copyable, callable when
// non-empty (calling an empty Function is undefined; `operator bool` tells), assignable from
// nullptr, and a target that is itself an empty Function/std::function is still stored
// (no empty-target collapsing). Two deliberate deviations keep it a drop-in for the
// std::function-based API it replaced:
//   * the call operator is const (as in std::function): constness of the wrapper does not
//     propagate to the target, so `const Function&` dispatch tables work;
//   * a target whose own result type is not `R` is accepted whenever the call is well formed
//     and the result converts (for `R = void` the result is discarded), as std::function does.
#include <cstddef>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace netlab::kernel {

template <class Sig>
class Function;

template <class R, class... Args>
class Function<R(Args...)> {
public:
    static constexpr std::size_t kInlineBytes = 64;

    Function() noexcept = default;
    Function(std::nullptr_t) noexcept {}

    template <class F>
        requires(!std::is_same_v<std::remove_cvref_t<F>, Function> && !std::is_same_v<std::remove_cvref_t<F>, std::nullptr_t> &&
                 std::is_invocable_r_v<R, std::decay_t<F>&, Args...>)
    Function(F&& f) {  // NOLINT(google-explicit-constructor): implicit like std::function
        emplace<std::decay_t<F>>(std::forward<F>(f));
    }

    Function(Function&& o) noexcept { steal(o); }
    Function& operator=(Function&& o) noexcept {
        if (this != &o) {
            reset();
            steal(o);
        }
        return *this;
    }
    Function& operator=(std::nullptr_t) noexcept {
        reset();
        return *this;
    }
    template <class F>
        requires(!std::is_same_v<std::remove_cvref_t<F>, Function> && !std::is_same_v<std::remove_cvref_t<F>, std::nullptr_t> &&
                 std::is_invocable_r_v<R, std::decay_t<F>&, Args...>)
    Function& operator=(F&& f) {
        Function tmp(std::forward<F>(f));
        return *this = std::move(tmp);
    }
    Function(const Function&) = delete;
    Function& operator=(const Function&) = delete;
    ~Function() { reset(); }

    explicit operator bool() const noexcept { return vt_ != nullptr; }
    bool operator==(std::nullptr_t) const noexcept { return vt_ == nullptr; }

    R operator()(Args... args) const { return vt_->call(storage(), std::forward<Args>(args)...); }

    void swap(Function& o) noexcept {
        Function tmp(std::move(o));
        o = std::move(*this);
        *this = std::move(tmp);
    }

private:
    struct VTable {
        R (*call)(void* self, Args&&... args);
        void (*relocate)(void* dst, void* src) noexcept;  // move-construct into dst, destroy src
        void (*destroy)(void* self) noexcept;
    };

    template <class F>
    static constexpr bool fits_inline = sizeof(F) <= kInlineBytes && alignof(F) <= alignof(std::max_align_t) &&
                                        std::is_nothrow_move_constructible_v<F>;

    template <class F>
    struct Inline {
        static R call(void* self, Args&&... args) {
            if constexpr (std::is_void_v<R>) std::invoke(*static_cast<F*>(self), std::forward<Args>(args)...);
            else return std::invoke(*static_cast<F*>(self), std::forward<Args>(args)...);
        }
        static void relocate(void* dst, void* src) noexcept {
            F* s = static_cast<F*>(src);
            ::new (dst) F(std::move(*s));
            s->~F();
        }
        static void destroy(void* self) noexcept { static_cast<F*>(self)->~F(); }
        static constexpr VTable vt{&call, &relocate, &destroy};
    };

    template <class F>
    struct Boxed {  // storage holds an F* (owning)
        static F*& ptr(void* self) noexcept { return *static_cast<F**>(self); }
        static R call(void* self, Args&&... args) {
            if constexpr (std::is_void_v<R>) std::invoke(*ptr(self), std::forward<Args>(args)...);
            else return std::invoke(*ptr(self), std::forward<Args>(args)...);
        }
        static void relocate(void* dst, void* src) noexcept {
            *static_cast<F**>(dst) = ptr(src);
            ptr(src) = nullptr;
        }
        static void destroy(void* self) noexcept { delete ptr(self); }
        static constexpr VTable vt{&call, &relocate, &destroy};
    };

    template <class F, class... A>
    void emplace(A&&... a) {
        if constexpr (fits_inline<F>) {
            ::new (storage()) F(std::forward<A>(a)...);
            vt_ = &Inline<F>::vt;
        } else {
            *static_cast<F**>(storage()) = new F(std::forward<A>(a)...);
            vt_ = &Boxed<F>::vt;
        }
    }
    void steal(Function& o) noexcept {
        vt_ = o.vt_;
        if (vt_) {
            vt_->relocate(storage(), o.storage());
            o.vt_ = nullptr;
        }
    }
    void reset() noexcept {
        if (vt_) {
            vt_->destroy(storage());
            vt_ = nullptr;
        }
    }
    void* storage() noexcept { return &buf_; }
    void* storage() const noexcept { return const_cast<void*>(static_cast<const void*>(&buf_)); }

    alignas(std::max_align_t) std::byte buf_[kInlineBytes];
    const VTable* vt_ = nullptr;
};

template <class R, class... Args>
void swap(Function<R(Args...)>& a, Function<R(Args...)>& b) noexcept {
    a.swap(b);
}

}  // namespace netlab::kernel
