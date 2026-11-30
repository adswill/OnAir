// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Occupancy heat map: for each row (a channel or a frequency bin) and each column (an hour or a quarter-hour of the day) the share of
// samples that were busy, summed over every day fed in. Pure: no clock, no UI; the caller says when each sample was taken.
#pragma once
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace dect2::occheat {

class Heat {
public:
    Heat(int rows, int cols)
        : rows_(rows > 0 ? rows : 0), cols_(cols > 0 ? cols : 0),
          busy_(static_cast<size_t>(rows_) * static_cast<size_t>(cols_), 0), total_(busy_.size(), 0) {}

    int rows() const { return rows_; }
    int cols() const { return cols_; }

    // one sample for a cell; out-of-range cells are ignored
    void add(int row, int col, bool busy) {
        if (!inside(row, col)) return;
        const size_t i = index(row, col);
        total_[i]++;
        if (busy) busy_[i]++;
    }

    // one sample taken at a UTC unix time, placed in the column of its local time of day (utcOffsetSec: local minus UTC)
    void addAt(int row, int64_t unixSec, int utcOffsetSec, bool busy) { add(row, columnOf(unixSec, utcOffsetSec, cols_), busy); }

    // busy share 0..100 of a cell, or -1 when the cell has no samples yet
    double percent(int row, int col) const {
        if (!inside(row, col)) return -1;
        const size_t i = index(row, col);
        return total_[i] ? 100.0 * busy_[i] / total_[i] : -1;
    }

    // how many samples the cell holds (0 when none or out of range)
    uint32_t samples(int row, int col) const { return inside(row, col) ? total_[index(row, col)] : 0; }

    // add another map of the same shape (days recorded by another run); other shapes are ignored
    void merge(const Heat& o) {
        if (o.rows_ != rows_ || o.cols_ != cols_) return;
        for (size_t i = 0; i < total_.size(); i++) { busy_[i] += o.busy_[i]; total_[i] += o.total_[i]; }
    }

    void clear() {
        for (size_t i = 0; i < total_.size(); i++) { busy_[i] = 0; total_[i] = 0; }
    }

    // the rows that hold at least one sample, ascending
    std::vector<int> rowsWithData() const {
        std::vector<int> r;
        for (int row = 0; row < rows_; row++)
            for (int c = 0; c < cols_; c++)
                if (total_[index(row, c)]) { r.push_back(row); break; }
        return r;
    }

    // a map of the given rows only, in the order given (rows out of range come out empty)
    Heat slice(const std::vector<int>& rows) const {
        Heat out(static_cast<int>(rows.size()), cols_);
        for (size_t i = 0; i < rows.size(); i++)
            for (int c = 0; c < cols_; c++) {
                if (!inside(rows[i], c)) continue;
                const size_t s = index(rows[i], c), d = out.index(static_cast<int>(i), c);
                out.busy_[d] = busy_[s];
                out.total_[d] = total_[s];
            }
        return out;
    }

    // text form: one line per cell with samples, "row col busy total"
    std::string save() const {
        std::string s;
        for (int r = 0; r < rows_; r++)
            for (int c = 0; c < cols_; c++) {
                const size_t i = index(r, c);
                if (total_[i]) s += std::to_string(r) + " " + std::to_string(c) + " " + std::to_string(busy_[i]) + " " + std::to_string(total_[i]) + "\n";
            }
        return s;
    }

    // adds the cells of save()'s text; lines that do not parse or are out of range are skipped
    void load(const std::string& text) {
        std::istringstream in(text);
        int r = 0, c = 0;
        uint32_t b = 0, t = 0;
        while (in >> r >> c >> b >> t)
            if (inside(r, c) && b <= t) { busy_[index(r, c)] += b; total_[index(r, c)] += t; }
    }

    // column of a unix time for a grid of `cols` equal parts of the local day (24 for hours, 96 for quarter-hours); -1 if cols < 1
    static int columnOf(int64_t unixSec, int utcOffsetSec, int cols) {
        if (cols < 1) return -1;
        int64_t local = (unixSec + utcOffsetSec) % 86400;
        if (local < 0) local += 86400;
        return static_cast<int>(local * cols / 86400);
    }

private:
    bool inside(int row, int col) const { return row >= 0 && row < rows_ && col >= 0 && col < cols_; }
    size_t index(int row, int col) const { return static_cast<size_t>(row) * static_cast<size_t>(cols_) + static_cast<size_t>(col); }

    int rows_, cols_;
    std::vector<uint32_t> busy_, total_;
};

}  // namespace dect2::occheat
