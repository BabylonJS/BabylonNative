'use strict';
const common = require('../../common');
const assert = require('assert');
const addon = require(`./build/${common.buildType}/test_type_tag`);

for (const index of [0, 1, 2, 3]) {
  const object = {};
  assert.strictEqual(addon.tag(object, index), 0);
  assert.strictEqual(addon.check(object, index), true);
  assert.strictEqual(addon.check(object, (index + 1) % 4), false);
  assert.notStrictEqual(addon.tag(object, index), 0);
  assert.deepStrictEqual(Reflect.ownKeys(object), []);
  assert.strictEqual(addon.check(Object.create(object), index), false);
  assert.strictEqual(addon.check(Object.assign({}, object), index), false);
}

for (const object of [[], () => {}]) {
  assert.strictEqual(addon.tag(object, 0), 0);
  assert.strictEqual(addon.check(object, 0), true);
}

const symbol = Symbol('property');
const original = {};
Object.defineProperty(original, 'hidden', { value: 1 });
Object.defineProperty(original, symbol, { value: 2 });
addon.tag(original, 0);
const copy = Object.defineProperties({}, Object.getOwnPropertyDescriptors(original));
assert.deepStrictEqual(Reflect.ownKeys(original), ['hidden', symbol]);
assert.strictEqual(addon.check(copy, 0), false);

const originalGet = WeakMap.prototype.get;
const originalSet = WeakMap.prototype.set;
const originalHas = WeakMap.prototype.has;
try {
  WeakMap.prototype.get = WeakMap.prototype.set = WeakMap.prototype.has = () => {
    throw new Error('Replaced WeakMap method');
  };
  const object = {};
  assert.strictEqual(addon.tag(object, 0), 0);
  assert.strictEqual(addon.check(object, 0), true);
} finally {
  WeakMap.prototype.get = originalGet;
  WeakMap.prototype.set = originalSet;
  WeakMap.prototype.has = originalHas;
}

addon.invalidArguments();
assert.strictEqual(addon.cppTag(), true);

const external = addon.external();
assert.strictEqual(addon.check(external, 0), false);
assert.strictEqual(addon.tag(external, 0), 0);
assert.strictEqual(addon.check(external, 0), true);
assert.strictEqual(addon.check(external, 1), false);
assert.notStrictEqual(addon.tag(external, 1), 0);

const a = new addon.A();
const b = new addon.B();
const fake = Object.create(addon.A.prototype);
const inherited = Object.create(a);
assert.strictEqual(a.read(), 41);
assert.strictEqual(addon.isWrapped(a), true);
assert.strictEqual(addon.isWrapped(fake), false);
assert.strictEqual(addon.isWrapped(inherited), false);
assert.throws(() => fake.read(), TypeError);
assert.throws(() => inherited.read(), TypeError);
Object.setPrototypeOf(b, addon.A.prototype);
assert.strictEqual(addon.isWrapped(b), true);
assert.throws(() => b.read(), TypeError);
assert.strictEqual(a.read(), 41);

addon.removeWrap(a);
assert.strictEqual(addon.isWrapped(a), false);
