#pragma once
// Inside the module: a sort that keeps the order of equals, so that every standard library gives the same ground and the
// same steps. It is also a tenth of the code of std::sort, which counts in a browser.
#include <algorithm>
#include <cstddef>
#include <functional>
#include <span>
#include <utility>
#include <vector>

namespace engine::navigation::detail {
template <class T, class Less> void sorted(std::span<T> all, const Less& less) {
    constexpr std::size_t run = 12;
    const auto count = all.size();
    for (std::size_t from = 0; from < count; from += run)
        for (std::size_t i = from + 1; i < std::min(from + run, count); ++i) {
            if (!less(all[i], all[i - 1]))
                continue;
            T one = std::move(all[i]);
            std::size_t to = i;
            for (; to > from && less(one, all[to - 1]); --to)
                all[to] = std::move(all[to - 1]);
            all[to] = std::move(one);
        }
    if (count <= run)
        return;
    std::vector<T> other(all.begin(), all.end());
    T *a = all.data(), *b = other.data();
    for (std::size_t width = run; width < count; width *= 2, std::swap(a, b))
        for (std::size_t at = 0; at < count; at += 2 * width) {
            const auto middle = std::min(at + width, count), end = std::min(at + 2 * width, count);
            for (std::size_t i = at, j = middle, k = at; k < end; ++k)
                b[k] = std::move(j == end || (i < middle && !less(a[j], a[i])) ? a[i++] : a[j++]);
        }
    if (a != all.data())
        std::move(a, a + count, all.data());
}
template <class List, class Less = std::less<>> void sort(List&& all, const Less& less = {}) { sorted(std::span(all), less); }
} // namespace engine::navigation::detail
