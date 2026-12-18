#!/usr/bin/env node

import assert from "node:assert/strict";
import { buildMarkdown } from "./resource-report.mjs";

function report(revision, textureCount, textureBytes) {
    return {
        schemaVersion: 1,
        reportType: "validation-resources",
        revision,
        environment: {
            os: "Windows",
            graphicsApi: "D3D11",
            renderer: "Direct3D 11",
            jsEngine: "V8",
            configuration: "RelWithDebInfo",
        },
        settings: {
            validationProfile: "",
            testFilters: [],
            testIndices: [1],
            includeExcluded: false,
            runOnce: false,
            stopOnFirstFailure: false,
            captureFrame: 0,
        },
        tests: [{
            index: 1,
            title: "Resource fixture",
            referenceImage: "fixture.png",
            resources: {
                numPrograms: 2,
                numShaders: 4,
                numTextures: textureCount,
                numVertexBuffers: 3,
                textureMemoryUsed: String(textureBytes),
                renderTargetMemoryUsed: "0",
                gpuMemoryUsed: "-9223372036854775808",
            },
        }],
    };
}

const base = report("base", 3, 1048576);
const head = report("head", 5, 3145728);

const current = buildMarkdown(head);
assert.match(current, /Largest resource snapshots/);
assert.match(current, /3\.00 MiB/);
assert.match(current, /GPU used \|/);

const comparison = buildMarkdown(head, base);
assert.match(comparison, /1 of 1 test entries changed/);
assert.match(comparison, /numTextures \+2/);
assert.match(comparison, /textureMemoryUsed \+2\.00 MiB/);
assert.match(comparison, /Compared with base revision `base`/);

const reorderedBase = report("reordered-base", 5, 3145728);
reorderedBase.tests.push({
    ...reorderedBase.tests[0],
    index: 2,
    title: "Second fixture",
    referenceImage: "second.png",
});
const reorderedHead = JSON.parse(JSON.stringify(reorderedBase));
reorderedHead.revision = "reordered-head";
reorderedHead.tests.reverse();
assert.match(buildMarkdown(reorderedHead, reorderedBase), /test execution order differs/);

const includedExcluded = JSON.parse(JSON.stringify(head));
includedExcluded.settings.includeExcluded = true;
assert.match(buildMarkdown(includedExcluded, base), /test selections differ/);

const unavailable = report("unavailable", 5, 3145728);
unavailable.tests[0].resources = null;
unavailable.tests[0].reason = "no completed frame";
assert.match(buildMarkdown(unavailable), /Missing snapshot reasons: 1× no completed frame/);

console.log("resource-report tests passed");
