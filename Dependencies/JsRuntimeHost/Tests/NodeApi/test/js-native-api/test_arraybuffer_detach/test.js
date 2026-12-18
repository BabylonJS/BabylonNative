'use strict';
const common = require('../../common');
const assert = require('assert');
const addon = require(`./build/${common.buildType}/test_arraybuffer_detach`);

addon.invalidArguments();

const nonBuffers = [undefined, null, 2, 'foo', {}, new Uint8Array(8)];
for (let i = 0; i < nonBuffers.length; ++i) {
  assert.strictEqual(addon.isDetached(nonBuffers[i]), false);
  assert.notStrictEqual(addon.detach(nonBuffers[i]), 0);
}

const empty = new ArrayBuffer(0);
assert.strictEqual(addon.isDetached(empty), false);

const buffer = new ArrayBuffer(16);
const view = new Uint8Array(buffer);
for (let i = 0; i < view.length; ++i) {
  view[i] = i + 1;
}
assert.strictEqual(addon.isDetached(buffer), false);

let detached = false;
try {
  assert.strictEqual(addon.detach(buffer), 0);
  detached = true;
} catch (err) {
  assert.strictEqual(err.code, 'ENOTSUP');
}

if (detached) {
  assert.strictEqual(addon.isDetached(buffer), true);
  assert.strictEqual(buffer.byteLength, 0);
  assert.strictEqual(view.byteLength, 0);
  const info = addon.info(buffer);
  assert.strictEqual(info.byteLength, 0);
  assert.strictEqual(info.hasData, false);

  const cppResult = addon.cppDetach(new ArrayBuffer(24));
  assert.strictEqual(cppResult.beforeLength, 24);
  assert.strictEqual(cppResult.detached, true);
  assert.strictEqual(cppResult.byteLength, 0);
  assert.strictEqual(cppResult.hasData, false);
} else {
  assert.strictEqual(addon.isDetached(buffer), false);
  assert.strictEqual(buffer.byteLength, 16);
  assert.strictEqual(view.byteLength, 16);
  for (let i = 0; i < view.length; ++i) {
    assert.strictEqual(view[i], i + 1);
  }
  view[0] = 90;
  assert.strictEqual(view[0], 90);
  const info = addon.info(buffer);
  assert.strictEqual(info.byteLength, 16);
  assert.strictEqual(info.hasData, true);

  const cppBuffer = new ArrayBuffer(24);
  const cppView = new Uint8Array(cppBuffer);
  cppView[0] = 42;
  let threwEnotsup = false;
  try {
    addon.cppDetach(cppBuffer);
  } catch (err) {
    assert.strictEqual(err.code, 'ENOTSUP');
    threwEnotsup = true;
  }
  assert.strictEqual(threwEnotsup, true);
  assert.strictEqual(addon.isDetached(cppBuffer), false);
  assert.strictEqual(cppBuffer.byteLength, 24);
  assert.strictEqual(cppView[0], 42);
}
