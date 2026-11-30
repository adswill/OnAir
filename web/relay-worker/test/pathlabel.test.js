// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Path labels (RELAY_PATH_LABELS=1, the staging relay on workers.dev): /l/<label>/rest and the cookie that routes the page's absolute paths.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { pathLabel } from '../src/lib.js';

test('a /l/<label>/ path names the label and the rest', () => {
  assert.deepEqual(pathLabel('/l/abcdefghij/', ''), { label: 'abcdefghij', rest: '/' });
  assert.deepEqual(pathLabel('/l/abcdefghij', ''), { label: 'abcdefghij', rest: '/' });
  assert.deepEqual(pathLabel('/l/abcdefghij/web/v1/info', ''), { label: 'abcdefghij', rest: '/web/v1/info' });
});
test('the cookie routes other paths, never the relay\'s own', () => {
  assert.deepEqual(pathLabel('/app.js', 'x=1; onair_rl=abcdefghij'), { label: 'abcdefghij', rest: null });
  assert.equal(pathLabel('/relay/v1/host', 'onair_rl=abcdefghij'), null);
  assert.equal(pathLabel('/relay/v1/status', 'onair_rl=abcdefghij'), null);
  assert.equal(pathLabel('/api/v1/servers', 'onair_rl=abcdefghij'), null);
});
test('bad labels and no cookie give nothing', () => {
  assert.equal(pathLabel('/l/ABCDEFGHIJ/', ''), null);
  assert.equal(pathLabel('/l/abc/', ''), null);
  assert.equal(pathLabel('/app.js', ''), null);
  assert.equal(pathLabel('/app.js', 'onair_rl=abcdefghij1'), null);
  assert.equal(pathLabel('/app.js', 'xonair_rl=abcdefghij'), null);
});
