import assert from "node:assert/strict";
import test from "node:test";

import { summarizeSceneSources } from "./report-babylonjs-inputs.mjs";

test("classifies validation scene sources and implicit snippet revisions", () => {
    assert.deepEqual(summarizeSceneSources([
        { playgroundId: "#EXPLICIT#4" },
        { playgroundId: "#IMPLICIT" },
        { sceneFolder: "/Scenes/Test/", sceneFilename: "test.babylon" },
        { scriptToRun: "/Demos/Test/test.js" },
        {},
    ]), {
        snippets: 2,
        implicitSnippetRevisions: 1,
        sceneFiles: 1,
        demoScripts: 1,
        other: 1,
    });
});
