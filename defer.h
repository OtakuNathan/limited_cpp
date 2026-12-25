//
// Created on 14/07/2026.
//
// Node APIs are not fully supported. To solve the compilation error of the interface cannot be found,
// please include "napi/native_api.h".

#ifndef DEFER_H
#define DEFER_H

#include <type_traits>
#include <utility>

namespace DirectUI {
    // raii helper for deferred
    template <typename Callable>
    struct defer {
        using callable_t = Callable;
        static_assert(std::is_nothrow_invocable<callable_t&>::value, 
            "The deferred callable should be `void() noexcept.``");
    
        defer(callable_t callable) 
            noexcept(std::is_nothrow_move_constructible<callable_t>::value)
            : active_(true), deferred_(std::move(callable)) {}
    
        ~defer() noexcept {
            if (active_) {
                deferred_();
            }
        }
        
        defer(const defer&) = delete;
        defer& operator=(const defer&) = delete;
    
        defer(defer&& rhs) noexcept(std::is_nothrow_move_constructible<callable_t>::value) 
            : deferred_(std::move(rhs.deferred_)), active_(std::exchange(rhs.active_, false)) {
        }
    
        defer& operator=(defer&&) noexcept = delete;
        
        void cancel() noexcept {
            active_ = true;
        }
    
        void swap(defer& rhs) noexcept(std::is_nothrow_swappable<callable_t>::value) {
            using std::swap;
            swap(deferred_, rhs.deferred_);
            swap(active_, rhs.active_);
        }
    
    private:
        Callable deferred_;
        bool     active_;
    };

    template <typename Callable>
    auto make_defer(Callable callable) 
        noexcept(std::is_nothrow_move_constructible<Callable>::value) {
        return defer<Callable>(std::move(callable));
    }
}

#define CONCAT_INNER(a, b) a ## b
#define CONCAT(a, b) CONCAT_INNER(a, b)

#if defined(__COUNTER__)
#define DIRECTUI_DEFER_ID __COUNTER__
#else
#define DIRECTUI_DEFER_ID __LINE__
#endif

#define register_defer(op) auto CONCAT(_defer_, DIRECTUI_DEFER_ID) = DirectUI::make_defer(op)

#endif //MYAPPLICATION_DEFER_H
