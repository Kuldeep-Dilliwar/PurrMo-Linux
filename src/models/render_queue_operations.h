#pragma once

#include <algorithm>
#include <vector>

namespace purrmo {

class RenderQueueOperations {
public:
    template <typename T, typename Pred>
    static std::vector<T> moveUp(std::vector<T> list, Pred predicate) {
        auto it = std::find_if(list.begin(), list.end(), predicate);
        if (it == list.end() || it == list.begin()) return list;
        std::iter_swap(it, std::prev(it));
        return list;
    }

    template <typename T, typename Pred>
    static std::vector<T> moveDown(std::vector<T> list, Pred predicate) {
        auto it = std::find_if(list.begin(), list.end(), predicate);
        if (it == list.end() || std::next(it) == list.end()) return list;
        std::iter_swap(it, std::next(it));
        return list;
    }

    template <typename T, typename Pred>
    static std::vector<T> moveToTop(std::vector<T> list, Pred predicate) {
        auto it = std::find_if(list.begin(), list.end(), predicate);
        if (it == list.end() || it == list.begin()) return list;
        std::rotate(list.begin(), it, std::next(it));
        return list;
    }

    template <typename T, typename Pred>
    static std::vector<T> removeMatching(std::vector<T> list, Pred predicate) {
        auto it = std::find_if(list.begin(), list.end(), predicate);
        if (it != list.end()) {
            list.erase(it);
        }
        return list;
    }
};

} // namespace purrmo
