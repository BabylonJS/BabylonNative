import { expect } from "chai";

describe("Browser globals", function () {
    it("defines self as the global object", function () {
        expect(self).to.equal(globalThis);
    });
});
