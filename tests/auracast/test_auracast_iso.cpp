// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISOAL of a BIS (Core spec vol 6 part G): unframed fragmentation and framed segmentation round trip through the reassembler, with lost, repeated and out-of-order payloads.
#include "dect2/auracast/auracast_isoal.h"
#include <cstdio>
using namespace dect2::auracast;
#include "../common/test_util.h"

static std::vector<uint8_t> sdu(int seed, size_t len) { std::vector<uint8_t> v(len); for (size_t i = 0; i < len; i++) v[i] = (uint8_t)(seed * 37 + i * 11 + (i >> 4)); return v; }

int main() {
    // unframed: 3 payloads per SDU, SDU lengths 0, 1, 60, 61, 150, 180 with maxPdu 60
    { IsoalReassembler r; r.configure(false, 3); r.start(0);
      const size_t lens[] = {0, 1, 60, 61, 150, 180, 59, 120};
      uint64_t q = 0;
      for (int k = 0; k < 8; k++) {
          std::vector<BisPayload> pl;
          CHECK(isoalFragment(sdu(k, lens[k]), 60, 3, pl), "fragment %d", k);
          for (auto& p : pl) { CHECK(r.push(q, p.llid, p.data.data(), p.data.size()), "push %d", (int)q); q++; }
          CHECK(!r.push(q - 1, 0, nullptr, 0), "a repeated payload is refused");
      }
      std::vector<IsoSdu> out; const int lost = r.finalize(q, out);
      CHECK(lost == 0 && out.size() == 8, "unframed: %zu SDUs, %d lost", out.size(), lost);
      for (size_t k = 0; k < out.size() && k < 8; k++) CHECK(out[k].data == sdu((int)k, lens[k]) && out[k].index == k, "unframed SDU %zu", k);
      std::vector<BisPayload> pl; CHECK(!isoalFragment(sdu(1, 181), 60, 3, pl), "too long for 3 payloads is refused"); }

    // unframed with a lost payload in the middle of SDU 1 and out-of-order arrival
    { IsoalReassembler r; r.configure(false, 3); r.start(0);
      std::vector<std::vector<BisPayload>> all(4);
      for (int k = 0; k < 4; k++) isoalFragment(sdu(k, 130), 60, 3, all[(size_t)k]);
      for (int k = 3; k >= 0; k--) for (int j = 0; j < 3; j++) { if (k == 1 && j == 1) continue; r.push((uint64_t)(k * 3 + j), all[(size_t)k][(size_t)j].llid, all[(size_t)k][(size_t)j].data.data(), all[(size_t)k][(size_t)j].data.size()); }
      std::vector<IsoSdu> out; const int lost = r.finalize(12, out);
      CHECK(lost == 1 && out.size() == 3, "one SDU lost: %zu SDUs, %d lost", out.size(), lost);
      CHECK(out.size() == 3 && out[0].index == 0 && out[1].index == 2 && out[2].index == 3, "the others survive"); }

    // unframed: joining mid-SDU starts at the next SDU
    { IsoalReassembler r; r.configure(false, 2); r.start(5); CHECK(r.next() == 6, "join at an SDU boundary: %d", (int)r.next()); }

    // framed: 2 SDUs per burst of 2 payloads, SDUs spread over the PDUs (some cross a PDU boundary)
    { IsoalReassembler r; r.configure(true, 1); r.start(0);
      std::vector<std::vector<uint8_t>> expect;
      for (int ev = 0; ev < 6; ev++) {
          std::vector<std::vector<uint8_t>> s = {sdu(ev * 2, 40 + (size_t)ev), sdu(ev * 2 + 1, 45)};
          std::vector<uint32_t> t = {0, 10000};
          std::vector<BisPayload> pl;
          CHECK(isoalSegment(s, t, 60, 2, pl), "segment event %d", ev);
          for (int j = 0; j < 2; j++) { CHECK(pl[(size_t)j].data.size() <= 60, "payload fits Max_PDU"); r.push((uint64_t)(ev * 2 + j), 2, pl[(size_t)j].data.data(), pl[(size_t)j].data.size()); }
          expect.push_back(s[0]); expect.push_back(s[1]);
      }
      std::vector<IsoSdu> out; const int lost = r.finalize(12, out);
      CHECK(lost == 0 && out.size() == 12, "framed: %zu SDUs, %d lost", out.size(), lost);
      for (size_t k = 0; k < out.size() && k < 12; k++) CHECK(out[k].data == expect[k] && out[k].timeOffsetUs == (k % 2 ? 10000 : 0) && out[k].counter / 2 == k / 2, "framed SDU %zu", k);
      std::vector<BisPayload> pl; CHECK(!isoalSegment({sdu(0, 100), sdu(1, 100)}, {0, 0}, 60, 2, pl), "does not fit: refused"); }

    // framed: a lost payload costs only the SDUs it touched; a continuation without its start is dropped
    { IsoalReassembler r; r.configure(true, 1); r.start(0);
      std::vector<std::vector<uint8_t>> s;
      for (int ev = 0; ev < 4; ev++) {
          std::vector<std::vector<uint8_t>> e = {sdu(ev, 50), sdu(ev + 10, 40)};
          s.push_back(e[0]); s.push_back(e[1]);
          std::vector<BisPayload> pl; isoalSegment(e, {0, 20000}, 60, 2, pl);
          for (int j = 0; j < 2; j++) { if (ev == 1 && j == 0) continue; r.push((uint64_t)(ev * 2 + j), 2, pl[(size_t)j].data.data(), pl[(size_t)j].data.size()); }
      }
      std::vector<IsoSdu> out; r.finalize(8, out);
      bool ok = out.size() >= 5;
      for (auto& u : out) { bool found = false; for (auto& e : s) if (e == u.data) found = true; ok = ok && found; }
      CHECK(ok, "framed with a loss: %zu SDUs, every one intact", out.size()); }

    // zero length framed padding payload is ignored
    { IsoalReassembler r; r.configure(true, 1); r.start(0); r.push(0, 2, nullptr, 0); std::vector<IsoSdu> out; CHECK(r.finalize(1, out) == 0 && out.empty(), "padding"); }
    return testSummary("auracast_iso");
}
