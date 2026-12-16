// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
'use strict';
const common = require('../../common');
const assert = require('assert');
const { CreateTooBigBigInt } = require(`../../js-native-api/test_bigint/build/${common.buildType}/test_bigint`);

// An engine without BigInt, such as the in-box Chakra, cannot parse the vendored test_bigint script. Its
// BigInt functions must still fail with an error script can detect, not crash or return a bogus value.
// Elsewhere the vendored script covers the same call.
if (typeof BigInt !== 'function') {
  assert.throws(CreateTooBigBigInt, { code: 'ENOTSUP' });
}
