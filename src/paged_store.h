#ifndef J2ME_VM_PAGED_STORE_H
#define J2ME_VM_PAGED_STORE_H

#include <cassert>
#include <cstddef>
#include <iterator>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

// Fixed power-of-two paged container with std::deque-style pointer/reference
// stability on push_back/emplace_back/resize, without libstdc++'s 512-byte
// deque block cap (which splits Obj into 2-element malloc chunks and thrashes
// Cortex-A9's 32 KiB L1D cache with an oversized block directory).
template <typename T, size_t PageShift>
class PagedStore {
    static_assert(PageShift >= 1 && PageShift <= 16, "PageShift out of range");
    static constexpr size_t PageSize = size_t(1) << PageShift;
    static constexpr size_t PageMask = PageSize - 1u;

    struct Page {
        alignas(T) unsigned char raw[PageSize * sizeof(T)];
    };

    std::vector<Page*> pages_;
    size_t size_ = 0;

    static T* elem_ptr(Page* p, size_t off) noexcept {
        return reinterpret_cast<T*>(p->raw + off * sizeof(T));
    }
    static const T* elem_ptr(const Page* p, size_t off) noexcept {
        return reinterpret_cast<const T*>(p->raw + off * sizeof(T));
    }
    T* slot_ptr(size_t idx) noexcept {
        return elem_ptr(pages_[idx >> PageShift], idx & PageMask);
    }
    const T* slot_ptr(size_t idx) const noexcept {
        return elem_ptr(pages_[idx >> PageShift], idx & PageMask);
    }
    void ensure_page_for(size_t idx) {
        const size_t p = idx >> PageShift;
        if (p >= pages_.size()) {
            const size_t need = p + 1u;
            pages_.reserve(need < 8u ? 8u : need);
            while (pages_.size() < need) pages_.push_back(new Page);
        }
    }
    void destroy_tail(size_t from) noexcept {
        if constexpr (!std::is_trivially_destructible<T>::value) {
            for (size_t i = size_; i > from; --i) {
                slot_ptr(i - 1u)->~T();
            }
        }
        size_ = from;
    }
    void release_unused_pages() noexcept {
        const size_t keep = (size_ + PageMask) >> PageShift;
        while (pages_.size() > keep) {
            delete pages_.back();
            pages_.pop_back();
        }
    }

public:
    using value_type = T;
    using size_type = size_t;
    using difference_type = ptrdiff_t;
    using reference = T&;
    using const_reference = const T&;

    template <bool IsConst>
    class Iter {
        using StorePtr = typename std::conditional<IsConst, const PagedStore*, PagedStore*>::type;
        StorePtr store_ = nullptr;
        size_t idx_ = 0;
    public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type = T;
        using difference_type = ptrdiff_t;
        using pointer = typename std::conditional<IsConst, const T*, T*>::type;
        using reference = typename std::conditional<IsConst, const T&, T&>::type;

        Iter() noexcept = default;
        Iter(StorePtr s, size_t i) noexcept : store_(s), idx_(i) {}
        reference operator*() const noexcept { return (*store_)[idx_]; }
        pointer operator->() const noexcept { return &(*store_)[idx_]; }
        Iter& operator++() noexcept { ++idx_; return *this; }
        Iter operator++(int) noexcept { Iter tmp = *this; ++idx_; return tmp; }
        Iter& operator--() noexcept { --idx_; return *this; }
        Iter operator--(int) noexcept { Iter tmp = *this; --idx_; return tmp; }
        Iter& operator+=(difference_type n) noexcept { idx_ = size_t(difference_type(idx_) + n); return *this; }
        Iter& operator-=(difference_type n) noexcept { idx_ = size_t(difference_type(idx_) - n); return *this; }
        Iter operator+(difference_type n) const noexcept { return Iter(store_, size_t(difference_type(idx_) + n)); }
        Iter operator-(difference_type n) const noexcept { return Iter(store_, size_t(difference_type(idx_) - n)); }
        difference_type operator-(const Iter& o) const noexcept { return difference_type(idx_) - difference_type(o.idx_); }
        reference operator[](difference_type n) const noexcept { return (*store_)[size_t(difference_type(idx_) + n)]; }
        bool operator==(const Iter& o) const noexcept { return idx_ == o.idx_; }
        bool operator!=(const Iter& o) const noexcept { return idx_ != o.idx_; }
        bool operator<(const Iter& o) const noexcept { return idx_ < o.idx_; }
        bool operator<=(const Iter& o) const noexcept { return idx_ <= o.idx_; }
        bool operator>(const Iter& o) const noexcept { return idx_ > o.idx_; }
        bool operator>=(const Iter& o) const noexcept { return idx_ >= o.idx_; }
    };

    using iterator = Iter<false>;
    using const_iterator = Iter<true>;

    PagedStore() noexcept = default;
    explicit PagedStore(size_t count) { resize(count); }
    PagedStore(const PagedStore&) = delete;
    PagedStore& operator=(const PagedStore&) = delete;
    PagedStore(PagedStore&& o) noexcept : pages_(std::move(o.pages_)), size_(o.size_) {
        o.size_ = 0;
    }
    PagedStore& operator=(PagedStore&& o) noexcept {
        if (this != &o) {
            clear();
            pages_ = std::move(o.pages_);
            size_ = o.size_;
            o.size_ = 0;
        }
        return *this;
    }
    ~PagedStore() noexcept { clear(); }

    size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }

    T& operator[](size_t i) noexcept {
        assert(i < size_);
        return *slot_ptr(i);
    }
    const T& operator[](size_t i) const noexcept {
        assert(i < size_);
        return *slot_ptr(i);
    }
    T& at(size_t i) noexcept {
        assert(i < size_);
        return *slot_ptr(i);
    }
    const T& at(size_t i) const noexcept {
        assert(i < size_);
        return *slot_ptr(i);
    }
    T& front() noexcept { return (*this)[0]; }
    const T& front() const noexcept { return (*this)[0]; }
    T& back() noexcept { return (*this)[size_ - 1u]; }
    const T& back() const noexcept { return (*this)[size_ - 1u]; }

    template <typename... Args>
    T& emplace_back(Args&&... args) {
        ensure_page_for(size_);
        T* dst = slot_ptr(size_);
        ::new (static_cast<void*>(dst)) T(std::forward<Args>(args)...);
        ++size_;
        return *dst;
    }
    void push_back(const T& v) { (void)emplace_back(v); }
    void push_back(T&& v) { (void)emplace_back(std::move(v)); }

    void pop_back() noexcept {
        assert(size_ > 0);
        --size_;
        if constexpr (!std::is_trivially_destructible<T>::value) {
            slot_ptr(size_)->~T();
        }
    }

    void clear() noexcept {
        destroy_tail(0);
        for (Page* p : pages_) delete p;
        pages_.clear();
    }

    void resize(size_t n) {
        if (n < size_) {
            destroy_tail(n);
            release_unused_pages();
        } else if (n > size_) {
            ensure_page_for(n - 1u);
            while (size_ < n) {
                ::new (static_cast<void*>(slot_ptr(size_))) T();
                ++size_;
            }
        }
    }

    void assign(size_t n, const T& val) {
        destroy_tail(0);
        if (n > 0) {
            ensure_page_for(n - 1u);
            for (size_t i = 0; i < n; ++i) {
                ::new (static_cast<void*>(slot_ptr(i))) T(val);
            }
            size_ = n;
        }
        release_unused_pages();
    }

    void swap(PagedStore& o) noexcept {
        pages_.swap(o.pages_);
        std::swap(size_, o.size_);
    }

    iterator begin() noexcept { return iterator(this, 0); }
    iterator end() noexcept { return iterator(this, size_); }
    const_iterator begin() const noexcept { return const_iterator(this, 0); }
    const_iterator end() const noexcept { return const_iterator(this, size_); }
};

#endif // J2ME_VM_PAGED_STORE_H
