//
// Created by Nathan on 10/12/2025.
//

#ifndef DYNAMIC_ARRAY_H
#define DYNAMIC_ARRAY_H

#include <cassert>
#include <type_traits>

#include "config.h"

#define preallocate (size_t(8))

namespace DirectUI {
    template <typename T_, bool =
#if __cplusplus >= 201103L
        std::is_trivially_copyable<T_>::value
#else
        std::tr1::is_pod<T_>::value
#endif
    >
        struct dynamic_array_base {
#if __cplusplus >= 201103L
        using value_type = T_;
        using size_type = std::size_t;
        using pointer = T_*;
        using const_pointer = const T_*;
        using reference = T_&;
        using const_reference = const T_&;
        using rvalue_reference = T_&&;
#else

        typedef T_ value_type;
        typedef std::size_t size_type;
        typedef T_* pointer;
        typedef const T_* const_pointer;
        typedef T_& reference;
        typedef const T_& const_reference;

#endif
        dynamic_array_base()
            : begin_(static_cast<pointer>(malloc(preallocate * sizeof(T_)))),
            size_(0), cap_(preallocate) {
            if (!begin_) {
                throw std::bad_alloc();
            }
        }

        dynamic_array_base(size_t n, const_reference v)
            : begin_(NULL), size_(0), cap_(0) {
            if (!reserve(n)) {
                throw std::bad_alloc();
            }
            for (size_t i = 0; i < n; ++i) {
                memcpy(begin_ + i, &v, sizeof(value_type));
            }
            size_ = n;
        }

        dynamic_array_base(const dynamic_array_base& rhs)
            : begin_(NULL), size_(0), cap_(0) {
            if (!reserve(rhs.size_)) {
                throw std::bad_alloc();
            }

            memcpy(begin_, rhs.begin_, rhs.size_ * sizeof(value_type));
            size_ = rhs.size_;
        }

        dynamic_array_base& operator=(const dynamic_array_base& rhs) {
            if (this != &rhs) {
                dynamic_array_base tmp(rhs);
                swap(tmp);
            }
            return *this;
        }

        bool reserve(size_type size) {
            assert(size < (size_t(1) << (sizeof(size_t) * 8 - 1)) && "invalid buff len requested.");
            if (size <= cap_) {
                return true;
            }
            using std::max;
            size_t len = max(size_t(1), cap_ ? cap_ : preallocate);
            while (len < size) { len <<= 1; }

            size_t count = 0;
            pointer buff = static_cast<pointer>(malloc(len * sizeof(T_)));
            if (!buff) {
                return false;
            }

            memset(buff, 0, len * sizeof(T_));
            memmove(buff, begin_, sizeof(T_) * size_);
            free(begin_);
            begin_ = buff;

            cap_ = len;
            return true;
        }

        bool resize(size_type size) {
            if (size <= size_) {
                memset(begin_ + size, 0, (size_ - size) * sizeof(value_type));
                size_ = size;
                return true;
            }

            if (!reserve(size)) {
                return false;
            }
            size_ = size;
            return true;
        }

        void swap(dynamic_array_base& rhs) NOEXCEPT {
            using std::swap;
            swap(begin_, rhs.begin_);
            swap(size_, rhs.size_);
            swap(cap_, rhs.cap_);
        }

#if __cplusplus >= 201103L
        dynamic_array_base(dynamic_array_base&& rhs) noexcept
            : begin_(rhs.begin_), size_(rhs.size_), cap_(rhs.cap_) {
            rhs.begin_ = nullptr;
            rhs.size_ = rhs.cap_ = 0;
        }

        dynamic_array_base& operator=(dynamic_array_base&& rhs) noexcept {
            if (this != &rhs) {
                dynamic_array_base tmp(std::move(rhs));
                swap(tmp);
            }
            return *this;
        }
#endif

        bool push_back(const_reference value) {
            if (!reserve(size_ + 1)) {
                return false;
            }
            memcpy(begin_ + size_, &value, sizeof(value_type));
            ++size_;
            return true;
        }

#if __cplusplus >= 201103L
        bool push_back(rvalue_reference value) NOEXCEPT {
            return push_back(value);
        }
#endif

        bool insert(size_t i, const_reference value) {
            if (i > size_) {
                return false;
            }

            if (i == size_) {
                push_back(value);
                return true;
            }

            if (!reserve(size_ + 1)) {
                return false;
            }
            memmove(begin_ + i + 1, begin_ + i, sizeof(value_type) * (size_ - i));
            memcpy(begin_ + i, &value, sizeof(value_type));
            ++size_;
            return true;
        }

        bool erase(size_t i) NOEXCEPT {
            if (i >= size_) {
                return false;
            }

            if (i == size_ - 1) {
                return pop_back();
            }

            memmove(begin_ + i, begin_ + i + 1, sizeof(value_type) * (size_ - i - 1));
            --size_;
            return true;
        }

        bool pop_back() NOEXCEPT {
            if (size_ == 0) {
                return false;
            }
            --size_;
            return true;
        }

        ~dynamic_array_base() NOEXCEPT {
            clear();
            free(begin_);
        }

        void clear() NOEXCEPT {
            size_ = 0;
        }

    protected:
        pointer   begin_;
        size_type size_;
        size_type cap_;
    };

    template <typename T_>
    struct dynamic_array_base <T_, false> {
    public:
#if __cplusplus >= 201103L
        using value_type = T_;
        using size_type = std::size_t;
        using pointer = T_*;
        using const_pointer = const T_*;
        using reference = T_&;
        using const_reference = const T_&;
        using rvalue_reference = T_&&;
#else
        typedef T_ value_type;
        typedef std::size_t size_type;
        typedef T_* pointer;
        typedef const T_* const_pointer;
        typedef T_& reference;
        typedef const T_& const_reference;
#endif
        dynamic_array_base()
            : begin_(static_cast<pointer>(malloc(preallocate * sizeof(T_)))), size_(0), cap_(preallocate) {
            memset(begin_, 0, preallocate * sizeof(T_));
            if (!begin_) {
                throw::std::bad_alloc();
            }
        }

#if __cplusplus >= 201103L
        template <typename T__ = value_type,
            typename = typename std::enable_if<std::is_copy_constructible<T__>::value, void>::type>
#endif
            dynamic_array_base(size_t n, const_reference v)
#if __cplusplus >= 201103L
            noexcept(std::is_nothrow_copy_constructible<value_type>::value)
#endif
            : begin_(NULL), size_(0), cap_(0) {
            if (!reserve(n)) {
                throw::std::bad_alloc();
            }

            try {
                for (size_t i = 0; i < n; ++i) {
                    new (begin_ + size_) T_(v);
                    ++size_;
                }
            } catch (...) {
                while (size_ > 0) {
                    --size_;
                    (begin_ + size_)->~value_type();
                }
                free(begin_);
                throw;
            }
        }

        ~dynamic_array_base() NOEXCEPT {
            clear();
            free(begin_);
        }

        dynamic_array_base(const dynamic_array_base& rhs)
            : begin_(NULL), size_(0), cap_(0) {
            if (!reserve(rhs.size_)) {
                throw::std::bad_alloc();
            }

            try {
                for (const_pointer i = rhs.begin_; i < rhs.begin_ + rhs.size_; ++i) {
                    new (begin_ + size_) T_(*i);
                    ++size_;
                }
            } catch (...) {
                while (size_ > 0) {
                    --size_;
                    (begin_ + size_)->~value_type();
                }
                free(begin_);
                throw;
            }
        }

        dynamic_array_base& operator=(const dynamic_array_base& rhs) {
            if (this != &rhs) {
                dynamic_array_base tmp(rhs);
                swap(tmp);
            }
            return *this;
        }

#if __cplusplus >= 201103L
        dynamic_array_base(dynamic_array_base&& rhs)
            : begin_(rhs.begin_), size_(rhs.size_), cap_(rhs.cap_) {
            rhs.begin_ = nullptr;
            rhs.size_ = rhs.cap_ = 0;
        }

        dynamic_array_base& operator=(dynamic_array_base&& rhs) NOEXCEPT {
            if (this != &rhs) {
                dynamic_array_base tmp(std::move(rhs));
                swap(tmp);
            }
            return *this;
        }
#endif

        void clear() NOEXCEPT {
            for (pointer i = begin_; i < begin_ + size_; ++i) {
                i->~value_type();
            }
            size_ = 0;
        }

        void swap(dynamic_array_base& rhs) NOEXCEPT {
            using std::swap;
            swap(begin_, rhs.begin_);
            swap(size_, rhs.size_);
            swap(cap_, rhs.cap_);
        }

        bool reserve(size_type size) NOEXCEPT {
            assert(size < (size_t(1) << (sizeof(size_t) * 8 - 1)) && "invalid buff len requested.");
            if (size <= cap_) {
                return true;
            }
            using std::max;
            size_t len = max(size_t(1), cap_ ? cap_ : preallocate);
            while (len < size) { len <<= 1; }

            size_t count = 0;
            pointer buff = static_cast<pointer>(malloc(len * sizeof(T_)));
            if (!buff) {
                return false;
            }
            memset(buff, 0, len * sizeof(T_));

            try {
                for (size_t i = 0; i < size_; ++i) {
                    relocate(buff + count, begin_ + i);
                    ++count;
                }

                for (size_t i = 0; i < size_; ++i) {
                    begin_[i].~value_type();
                }
                free(begin_);

                begin_ = buff;
            } catch (...) {
                while (count > 0) {
                    --count;
                    (buff + count)->~value_type();
                }
                free(buff);
                return false;
            }

            cap_ = len;
            return true;
        }

#if __cplusplus >= 201103L
        template <typename T__ = value_type>
        typename std::enable_if<std::is_default_constructible<T__>::value, bool>::type
            resize(size_type size) {
            if (size <= size_) {
                while (size_ > size) {
                    (begin_ + size_ - 1)->~value_type();
                    --size_;
                }
                return true;
            }

            if (!reserve(size)) {
                return false;
            }

            while (size_ < size) {
                new (begin_ + size_) value_type();
                ++size_;
            }
            return true;
        }


        template <typename T__ = value_type>
        typename std::enable_if<std::is_copy_constructible<T__>::value, bool>::type
            push_back(const_reference value) {
            if (!reserve(size_ + 1)) {
                return false;
            }
            new (begin_ + size_) T_(value);
            ++size_;
            return true;
        }

        template <typename T__ = value_type>
        typename std::enable_if<std::is_move_constructible<T__>::value, bool>::type
            push_back(rvalue_reference value) {
            if (!reserve(size_ + 1)) {
                return false;
            }
            new (begin_ + size_) T_(std::move(value));
            ++size_;
            return true;
        }

        template <typename T__ = value_type>
        typename std::enable_if<std::is_nothrow_move_constructible<T__>::value, bool>::type
            insert(size_t i, value_type&& value) noexcept {
            if (i > size_) {
                return false;
            }

            if (i == size_) {
                return push_back(std::move(value));
            }

            if (!reserve(size_ + 1)) {
                return false;
            }

            auto last = begin_ + size_ - 1;
            auto first = begin_ + i;
            auto o = begin_ + size_;
            while (last >= first) {
                relocate(o, last);
                --o;
                last->~value_type();
                --last;
            }
            new (last + 1) value_type(std::move(value));
            ++size_;
            return true;
        }

        template <typename T__ = value_type>
        typename std::enable_if<std::is_nothrow_copy_constructible<T__>::value, bool>::type
            insert(size_t i, const value_type& value) noexcept {
            if (i > size_) {
                return false;
            }

            if (i == size_) {
                return push_back(value);
            }

            if (!reserve(size_ + 1)) {
                return false;
            }

            auto last = begin_ + size_ - 1;
            auto first = begin_ + i;
            auto o = begin_ + size_;
            while (last >= first) {
                relocate(o, last);
                --o;
                last->~value_type();
                --last;
            }
            new (last + 1) value_type(value);
            ++size_;
            return true;
        }

        template <typename T__ = value_type>
        typename std::enable_if<!std::is_nothrow_copy_constructible<T__>::value
            && std::is_copy_constructible<T__>::value, bool>::type
            insert(size_t i, const value_type& value) {
            if (i > size_) {
                return false;
            }

            if (i == size_) {
                return push_back(value);
            }

            try {
                dynamic_array_base tmp;
                if (!tmp.reserve(size_ + 1)) {
                    return false;
                }

                for (auto begin = begin_; begin < begin_ + i; ++begin) {
                    tmp.push_back(*begin);
                }

                tmp.push_back(value);

                for (auto begin = begin_ + i; begin < begin_ + size_; ++begin) {
                    tmp.push_back(*begin);
                }
                swap(tmp);
                return true;
            } catch (...) {
                return false;
            }
        }

        template <typename T__ = value_type>
        typename std::enable_if<std::is_nothrow_move_constructible<T__>::value
            || std::is_nothrow_copy_constructible<T__>::value, bool>::type
            erase(size_t i) noexcept {
            if (i >= size_) {
                return false;
            }

            if (i == size_ - 1) {
                return pop_back();
            }

            auto begin = begin_ + i, end = begin_ + size_;
            for (; begin + 1 != end; ) {
                begin->~value_type();
                relocate(begin, begin + 1);
                ++begin;
            }
            begin->~value_type();
            --size_;
            return true;
        }

        template <typename T__ = value_type>
        typename std::enable_if<!std::is_nothrow_move_constructible<T__>::value
            && !std::is_nothrow_copy_constructible<T__>::value, bool>::type
            erase(size_t i) {
            if (i >= size_) {
                return false;
            }

            if (i == size_ - 1) {
                return pop_back();
            }

            try {
                dynamic_array_base tmp;
                if (!tmp.reserve(size_ - 1)) {
                    return false;
                }

                for (auto begin = begin_, end = begin_ + i; begin != end; ++begin) {
                    tmp.push_back(*begin);
                }

                for (auto begin = begin_ + i + 1, end = begin_ + size_; begin != end; ++begin) {
                    tmp.push_back(*begin);
                }

                swap(tmp);
                return true;
            } catch (...) {
                return false;
            }
        }
#else
        bool push_back(const_reference value) {
            if (!reserve(size_ + 1)) {
                return false;
            }
            new (begin_ + size_) T_(value);
            ++size_;
            return true;
        }

        bool insert(size_t i, const value_type& value) {
            if (i > size_) {
                return false;
            }

            if (i == size_) {
                return push_back(value);
            }

            try {
                dynamic_array_base tmp;
                if (!reserve(size_ + 1)) {
                    return false;
                }

                for (auto begin = begin_, end = begin_ + i; begin != end; ++begin) {
                    tmp.push_back(*begin);
                }

                tmp.push_back(value);

                for (auto begin = begin_ + i + 1, end = begin_ + size_; begin != end; ++begin) {
                    tmp.push_back(*begin);
                }

                swap(tmp);
                return true;
            } catch (...) {
                return false;
            }
        }

        bool erase(size_t i) {
            if (i >= size_) {
                return false;
            }

            if (i == size_ - 1) {
                return pop_back();
            }

            try {
                dynamic_array_base tmp;
                if (!reserve(size_ - 1)) {
                    return false;
                }

                for (pointer begin = begin_, end = begin_ + i; begin != end; ++begin) {
                    tmp.push_back(*begin);
                }

                for (pointer begin = begin_ + i + 1, end = begin_ + size_; begin != end; ++begin) {
                    tmp.push_back(*begin);
                }

                swap(tmp);
                return true;
            } catch (...) {
                return false;
            }
        }
#endif
        bool pop_back() NOEXCEPT {
            if (size_ == 0) {
                return false;
            }
            (begin_ + size_ - 1)->~value_type();
            --size_;
            return true;
        }
    protected:
        pointer   begin_;
        size_type size_;
        size_type cap_;
#if __cplusplus < 201103L
        void relocate(T_* to, T_* from) {
            new (to) T_(*from);
        }
#else
        template <typename T__ = T_>
        typename std::enable_if<std::is_nothrow_move_constructible<T__>::value, void>::type
            relocate(T_* to, T_* from) noexcept {
            new (to) T_(std::move(*from));
        }

        template <typename T__ = T_>
        typename std::enable_if<!std::is_nothrow_move_constructible<T__>::value, void>::type
            relocate(T_* to, T_* from) {
            new (to) T_(*from);
        }
#endif
    };

    template <typename T_>
    class dynamic_array
#if __cplusplus >= 201103L
        final
#endif
        : public dynamic_array_base<T_> {
    public:
#if __cplusplus < 201103L
        typedef dynamic_array_base<T_> base;
        typedef typename base::value_type value_type;
        typedef typename base::size_type size_type;
        typedef typename base::pointer pointer;
        typedef typename base::const_pointer const_pointer;
        typedef typename base::reference reference;
        typedef typename base::const_reference const_reference;

        dynamic_array() NOEXCEPT :
        dynamic_array_base<T_>() {}

        dynamic_array(size_t n, const_reference v) NOEXCEPT
            : dynamic_array_base<T_>(n, v) {}
#else
        using base = dynamic_array_base<T_>;

        using value_type = typename base::value_type;
        using size_type = typename base::size_type;
        using pointer = typename base::pointer;
        using const_pointer = typename base::const_pointer;
        using reference = typename base::reference;
        using const_reference = typename base::const_reference;
        using rvalue_reference = typename base::rvalue_reference;

        using base::base;
#endif
        pointer data() NOEXCEPT {
            return this->begin_;
        }

        const_pointer data() const NOEXCEPT {
            return this->begin_;
        }

        size_type size() const NOEXCEPT {
            return this->size_;
        }

        bool empty() const NOEXCEPT {
            return this->size_ == 0;
        }

        size_type capacity() const NOEXCEPT {
            return this->cap_;
        }

        reference operator[](size_type i) NOEXCEPT {
            assert(i >= 0 && i < this->size_ && "Invalid index");
            return this->begin_[i];
        }

        const_reference operator[](size_type i) const NOEXCEPT {
            assert(i >= 0 && i < this->size_ && "Invalid index");
            return this->begin_[i];
        }

        reference front() NOEXCEPT {
            return this->operator[](0);
        }

        const_reference front() const NOEXCEPT {
            return this->operator[](0);
        }

        reference back() NOEXCEPT {
            return this->operator[](this->size_ - 1);
        }

        const_reference back() const NOEXCEPT {
            return this->operator[](this->size_ - 1);
        }

        pointer begin() NOEXCEPT {
            return this->begin_;
        }

        pointer end() NOEXCEPT {
            return this->begin_ + this->size_;
        }

        const_pointer cbegin() const NOEXCEPT {
            return this->begin_;
        }

        const_pointer cend() const NOEXCEPT {
            return this->begin_ + this->size_;
        }
    };

    template <typename T_>
    void swap(dynamic_array<T_>& lhs, dynamic_array<T_>& rhs) NOEXCEPT {
        lhs.swap(rhs);
    }

}

#endif //DIRECT_UICOCOADEV_DYNAMIC_ARRAY_H
