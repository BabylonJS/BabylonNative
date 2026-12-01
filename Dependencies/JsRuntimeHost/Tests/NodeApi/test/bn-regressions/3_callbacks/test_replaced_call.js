// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
'use strict';
const common = require('../../common');
const assert = require('assert');
const addon = require(`../../js-native-api/3_callbacks/build/${common.buildType}/3_callbacks`);

// napi_call_function must invoke the callback directly, not through a call property that script can
// replace.
const originalCall = Function.prototype.call;
const unexpectedCall = () => {
  assert.fail('napi_call_function must not use a replaceable call property');
};
const callback = common.mustCall(function() {
  assert.strictEqual(this, undefined);
});
callback.call = unexpectedCall;
Function.prototype.call = unexpectedCall;
try {
  addon.RunCallbackWithRecv(callback, undefined);
} finally {
  Function.prototype.call = originalCall;
}
