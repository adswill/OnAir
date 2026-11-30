// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// reports-validate.js - checks the body of a decoder report before it is stored. Pure: no I/O, no imports.
// validateReport(body) returns {ok:true, value} with the cleaned fields, or {ok:false, error} with the first problem found.
// Rules: verdict works|fails; radio <=40 chars, trimmed; sample_rate integer 1000..100000000 or null; version '' or
// digits.digits[.digits]; country '' or two capital letters; note <=280 chars with http(s):// and www. links removed;
// show_name a boolean (default false).

const RADIO_MAX = 40;
const NOTE_MAX = 280;
const RATE_MIN = 1000;
const RATE_MAX = 100000000;

export function validateReport(body) {
  if (body === null || typeof body !== "object" || Array.isArray(body)) {
    return { ok: false, error: "body must be an object" };
  }
  if (body.verdict !== "works" && body.verdict !== "fails") {
    return { ok: false, error: "verdict must be works or fails" };
  }

  const radio = body.radio == null ? "" : body.radio;
  if (typeof radio !== "string") return { ok: false, error: "radio must be a string" };
  const radioTrim = radio.trim();
  if (radioTrim.length > RADIO_MAX) return { ok: false, error: "radio is longer than 40 characters" };

  const rate = body.sample_rate == null ? null : body.sample_rate;
  if (rate !== null && (!Number.isInteger(rate) || rate < RATE_MIN || rate > RATE_MAX)) {
    return { ok: false, error: "sample_rate must be an integer from 1000 to 100000000" };
  }

  const version = body.version == null ? "" : body.version;
  if (typeof version !== "string" || (version !== "" && !/^\d+\.\d+(\.\d+)?$/.test(version))) {
    return { ok: false, error: "version must be digits.digits or digits.digits.digits" };
  }

  const country = body.country == null ? "" : body.country;
  if (typeof country !== "string" || (country !== "" && !/^[A-Z]{2}$/.test(country))) {
    return { ok: false, error: "country must be two capital letters" };
  }

  const rawNote = body.note == null ? "" : body.note;
  if (typeof rawNote !== "string") return { ok: false, error: "note must be a string" };
  const note = rawNote
    .replace(/https?:\/\/\S*/gi, "")
    .replace(/www\.\S*/gi, "")
    .replace(/\s+/g, " ")
    .trim();
  if (note.length > NOTE_MAX) return { ok: false, error: "note is longer than 280 characters" };

  const showName = body.show_name == null ? false : body.show_name;
  if (typeof showName !== "boolean") return { ok: false, error: "show_name must be true or false" };

  return {
    ok: true,
    value: {
      verdict: body.verdict,
      radio: radioTrim,
      sample_rate: rate,
      version,
      country,
      note,
      show_name: showName,
    },
  };
}
