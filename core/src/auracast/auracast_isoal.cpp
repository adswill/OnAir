// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast_isoal.h"
#include <algorithm>

namespace dect2 {
namespace auracast {

bool isoalFragment(const std::vector<uint8_t>& sdu, int maxPdu, int n, std::vector<BisPayload>& out) {
    out.assign((size_t)n, BisPayload());
    const int len = (int)sdu.size();
    const int need = std::max(1, (len + maxPdu - 1) / maxPdu);
    if (need > n) return false;
    for (int i = 0; i < need; i++) {
        const int a = i * maxPdu, b = std::min(len, a + maxPdu);
        out[(size_t)i].data.assign(sdu.begin() + a, sdu.begin() + b);
        out[(size_t)i].llid = (i == need - 1) ? 0 : 1;
    }
    return true;      // the rest stay empty LLID 01 padding
}

bool isoalSegment(const std::vector<std::vector<uint8_t>>& sdus, const std::vector<uint32_t>& tofs, int maxPdu, int n, std::vector<BisPayload>& out) {
    out.assign((size_t)n, BisPayload());
    for (auto& p : out) p.llid = 2;
    int pdu = 0;
    auto room = [&]() { return maxPdu - (int)out[(size_t)pdu].data.size(); };
    for (size_t k = 0; k < sdus.size(); k++) {
        const std::vector<uint8_t>& s = sdus[k];
        size_t pos = 0; bool first = true;
        for (;;) {
            while (pdu < n && room() < (first ? 6 : 3)) pdu++;      // a new header + Time_Offset (+1 octet of data), or a continuation header (+1)
            if (pdu >= n) return false;
            const size_t hdr = first ? 5 : 2;                         // segmentation header (+ Time_Offset)
            const size_t take = std::min(s.size() - pos, (size_t)room() - hdr);
            const bool last = pos + take == s.size();
            std::vector<uint8_t>& d = out[(size_t)pdu].data;
            d.push_back((uint8_t)((first ? 0 : 1) | (last ? 2 : 0)));
            d.push_back((uint8_t)((first ? 3 : 0) + take));
            if (first) { const uint32_t t = tofs.size() > k ? tofs[k] : 0; d.push_back((uint8_t)t); d.push_back((uint8_t)(t >> 8)); d.push_back((uint8_t)(t >> 16)); }
            d.insert(d.end(), s.begin() + (ptrdiff_t)pos, s.begin() + (ptrdiff_t)(pos + take));
            pos += take; first = false;
            if (last) break;
        }
    }
    return true;
}

void IsoalReassembler::configure(bool framed, int fragsPerSdu) { framed_ = framed; frag_ = std::max(1, fragsPerSdu); }

void IsoalReassembler::start(uint64_t first) {
    started_ = true; next_ = first; pend_.clear(); buf_.clear(); inSdu_ = false;
    if (!framed_) next_ = (first + (uint64_t)frag_ - 1) / (uint64_t)frag_ * (uint64_t)frag_;   // join at an SDU boundary
}

bool IsoalReassembler::push(uint64_t counter, uint8_t llid, const uint8_t* d, size_t n) {
    if (!started_ || counter < next_ || pend_.count(counter)) return false;
    BisPayload& p = pend_[counter];
    p.llid = llid; p.data.assign(d, d + n);
    return true;
}

int IsoalReassembler::finalize(uint64_t upTo, std::vector<IsoSdu>& out) {
    int lost = 0;
    if (!started_) return 0;
    if (!framed_) {
        const uint64_t f = (uint64_t)frag_;
        while (next_ + f <= upTo) {
            IsoSdu s; s.index = next_ / f; s.counter = next_;
            bool done = false, bad = false;
            for (uint64_t q = next_; q < next_ + f && !done && !bad; q++) {
                auto it = pend_.find(q);
                if (it == pend_.end()) { bad = true; break; }
                const BisPayload& p = it->second;
                if (p.llid == 1 && p.data.empty()) continue;           // padding
                if (p.llid >= 2) { bad = true; break; }
                s.data.insert(s.data.end(), p.data.begin(), p.data.end());
                if (p.llid == 0) done = true;
            }
            if (done) out.push_back(std::move(s)); else lost++;
            pend_.erase(pend_.begin(), pend_.lower_bound(next_ + f));
            next_ += f;
        }
        return lost;
    }
    for (; next_ < upTo; next_++) {
        auto it = pend_.find(next_);
        if (it == pend_.end()) { if (inSdu_) { lost++; inSdu_ = false; buf_.clear(); } continue; }
        const std::vector<uint8_t>& d = it->second.data;
        size_t pos = 0;
        while (pos + 2 <= d.size()) {
            const bool cont = d[pos] & 1, cmplt = (d[pos] >> 1) & 1;
            const size_t len = d[pos + 1];
            pos += 2;
            if (pos + len > d.size()) break;                              // damaged
            const uint8_t* seg = d.data() + pos; pos += len;
            if (!cont) {
                if (inSdu_) lost++;
                if (len < 3) { inSdu_ = false; buf_.clear(); continue; }
                tofs_ = seg[0] | seg[1] << 8 | seg[2] << 16;
                buf_.assign(seg + 3, seg + len); inSdu_ = true; startCtr_ = next_;
            } else if (inSdu_) {
                buf_.insert(buf_.end(), seg, seg + len);
            } else continue;                                              // continuation of an SDU whose start was lost
            if (cmplt && inSdu_) {
                IsoSdu s; s.index = sduNo_++; s.counter = startCtr_; s.timeOffsetUs = tofs_; s.data = std::move(buf_);
                out.push_back(std::move(s)); buf_.clear(); inSdu_ = false;
            }
        }
    }
    pend_.erase(pend_.begin(), pend_.lower_bound(next_));
    return lost;
}

} // namespace auracast
} // namespace dect2
