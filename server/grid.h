#pragma once
// A uniform grid over the map for fast "what is near this spot?" queries.
//
// Instead of comparing a snake against every body point or food item in the world, the world is
// cut into square cells and each item is filed under its cell. A query then only looks at the few
// cells that overlap the area of interest.
//
// Usage each tick:  clear();  add(...) for every item;  build();  then forEachInBox(...).
// build() groups the items by cell with a counting sort, so each cell's items are contiguous in
// memory, and clear() keeps the memory, so a grid rebuilt every tick does not allocate.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

template <class T>
class SpatialGrid {
public:
    SpatialGrid(float width, float height, float cellSize)
        : cellSize_(cellSize),
          cols_(std::max(1, static_cast<int>(std::ceil(width / cellSize)))),
          rows_(std::max(1, static_cast<int>(std::ceil(height / cellSize)))),
          start_(static_cast<size_t>(cols_) * static_cast<size_t>(rows_) + 1, 0) {}

    // forgets every item but keeps the allocated memory
    void clear() {
        added_.clear();
        sorted_.clear();
        std::fill(start_.begin(), start_.end(), 0);
    }

    // files an item under the cell containing (x, y). positions outside the map go into the
    // nearest border cell. call build() after the last add()
    void add(float x, float y, const T &item) { added_.push_back({cellOf(x, y), item}); }

    // groups the added items by cell (counting sort)
    void build() {
        std::fill(start_.begin(), start_.end(), 0);
        for (const Slot &s : added_) ++start_[s.cell + 1];
        for (size_t c = 1; c < start_.size(); ++c) start_[c] += start_[c - 1];
        sorted_.resize(added_.size());
        cursor_.assign(start_.begin(), start_.end() - 1);
        for (const Slot &s : added_) sorted_[cursor_[s.cell]++] = s.item;
    }

    // calls fn(item) for every item in every cell that overlaps the box. Items just outside the
    // box can be passed too (the cells are bigger than the box), so callers still do their own
    // exact check. fn returns true to stop early; the result is true if the search was stopped.
    template <class F>
    bool forEachInBox(float x0, float y0, float x1, float y1, F &&fn) const {
        const int c0 = clampCol(x0), c1 = clampCol(x1), r0 = clampRow(y0), r1 = clampRow(y1);
        for (int r = r0; r <= r1; ++r) {
            for (int c = c0; c <= c1; ++c) {
                const size_t cell = static_cast<size_t>(r) * static_cast<size_t>(cols_) + c;
                for (uint32_t k = start_[cell]; k < start_[cell + 1]; ++k) {
                    if (fn(sorted_[k])) return true;
                }
            }
        }
        return false;
    }

    // calls fn(items, firstIndex) once for each ROW of cells that overlaps the box. items is all of
    // that row's items in the overlapped cells, as one contiguous block (cells in a row sit next to
    // each other in memory), and firstIndex is the position of its first item among all the items
    // of the grid in cell order. Much faster than visiting the cells one by one when many cells
    // are empty or small.
    template <class F>
    void forEachRowSpan(float x0, float y0, float x1, float y1, F &&fn) const {
        const int c0 = clampCol(x0), c1 = clampCol(x1), r0 = clampRow(y0), r1 = clampRow(y1);
        for (int r = r0; r <= r1; ++r) {
            const size_t first = start_[static_cast<size_t>(r) * static_cast<size_t>(cols_) + c0];
            const size_t last =
                start_[static_cast<size_t>(r) * static_cast<size_t>(cols_) + c1 + 1];
            fn(std::span<const T>(sorted_.data() + first, last - first), first);
        }
    }

    // the index of the cell that contains (x, y), the same one add() files an item under
    size_t cellIndexOf(float x, float y) const { return cellOf(x, y); }

    // calls fn(cellIndex) for every cell that overlaps the box
    template <class F>
    void forEachCellInBox(float x0, float y0, float x1, float y1, F &&fn) const {
        const int c0 = clampCol(x0), c1 = clampCol(x1), r0 = clampRow(y0), r1 = clampRow(y1);
        for (int r = r0; r <= r1; ++r) {
            for (int c = c0; c <= c1; ++c) fn(static_cast<size_t>(r) * cols_ + c);
        }
    }

    // the items filed under one cell (valid until the next clear() or build())
    std::span<const T> cell(size_t index) const {
        return {sorted_.data() + start_[index], start_[index + 1] - start_[index]};
    }

    size_t cellCount() const { return start_.size() - 1; }
    size_t size() const { return sorted_.size(); }

private:
    struct Slot {
        uint32_t cell;
        T item;
    };

    // clamping before the int conversion keeps huge or far-outside values well defined
    int clampCol(float x) const {
        return static_cast<int>(std::clamp(std::floor(x / cellSize_), 0.f, float(cols_ - 1)));
    }
    int clampRow(float y) const {
        return static_cast<int>(std::clamp(std::floor(y / cellSize_), 0.f, float(rows_ - 1)));
    }
    uint32_t cellOf(float x, float y) const {
        return static_cast<uint32_t>(clampRow(y)) * static_cast<uint32_t>(cols_) +
               static_cast<uint32_t>(clampCol(x));
    }

    float cellSize_;
    int cols_, rows_;
    std::vector<uint32_t> start_;   // start_[c] .. start_[c + 1] is cell c's range in sorted_
    std::vector<Slot> added_;       // items in the order they were added
    std::vector<T> sorted_;         // the same items grouped by cell
    std::vector<uint32_t> cursor_;  // scratch space for build()
};
