const { test } = require("node:test");
const assert = require("node:assert/strict");
const { compareTitles } = require("../compare-scenes.cjs");

test("scene comparison reports added and removed titles in sorted order", () => {
    const previous = { suites: [{ specs: [{ title: "Keep" }, { title: "Remove" }] }] };
    const current = { suites: [{ specs: [{ title: "Keep" }, { title: "Add" }] }] };
    assert.deepEqual(compareTitles(previous, current), { added: ["Add"], removed: ["Remove"] });
});

test("scene comparison rejects ambiguous duplicate titles", () => {
    const duplicate = { suites: [{ specs: [{ title: "Scene" }, { title: "Scene" }] }] };
    assert.throws(() => compareTitles(duplicate, { suites: [] }), /duplicate scene titles/);
});
