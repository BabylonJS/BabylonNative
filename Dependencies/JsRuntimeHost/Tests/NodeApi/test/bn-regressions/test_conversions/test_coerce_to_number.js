// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
'use strict';
const common = require('../../common');
const assert = require('assert');
const test = require(`../../js-native-api/test_conversions/build/${common.buildType}/test_conversions`);

// napi_coerce_to_number is ECMAScript ToNumber (ECMA-262 7.1.4), which throws a TypeError for a Symbol and
// for a BigInt, including one that ToPrimitive returns. test_conversions/test.js covers the Symbol case, but
// it is excluded on several engines for unrelated defects. Cases from test262
// test/built-ins/isNaN/return-abrupt-from-tonumber-number-symbol.js and
// test/language/expressions/unary-plus/bigint-throws.js.
assert.throws(() => test.toNumber(Symbol('test')), TypeError);
assert.strictEqual(test.toNumber({ valueOf() { return -0; } }), -0);
if (typeof BigInt === 'function') {
  assert.throws(() => test.toNumber(BigInt(1)), TypeError);
  assert.throws(() => test.toNumber(Object(BigInt(1))), TypeError);
}
