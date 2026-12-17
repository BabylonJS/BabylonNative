#!/usr/bin/env node

import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

const resourceMetrics = [
    "numDynamicIndexBuffers",
    "numDynamicVertexBuffers",
    "numFrameBuffers",
    "numIndexBuffers",
    "numOcclusionQueries",
    "numPrograms",
    "numShaders",
    "numTextures",
    "numUniforms",
    "numVertexBuffers",
    "numVertexLayouts",
    "textureMemoryUsed",
    "renderTargetMemoryUsed",
    "transientVertexBufferUsed",
    "transientIndexBufferUsed",
    "gpuMemoryUsed",
];

const byteMetrics = new Set([
    "textureMemoryUsed",
    "renderTargetMemoryUsed",
    "transientVertexBufferUsed",
    "transientIndexBufferUsed",
    "gpuMemoryUsed",
]);

function usage() {
    console.error("Usage: node resource-report.mjs <head.json> [--base <base.json>] [--output <summary.md>]");
}

function parseArguments(argv) {
    if (argv.length === 0) {
        usage();
        process.exitCode = 2;
        return null;
    }
    const result = { head: argv[0], base: null, output: null };
    for (let index = 1; index < argv.length; ++index) {
        const argument = argv[index];
        if ((argument === "--base" || argument === "--output") && index + 1 < argv.length) {
            result[argument.slice(2)] = argv[++index];
        } else {
            usage();
            process.exitCode = 2;
            return null;
        }
    }
    return result;
}

function readReport(filename) {
    const report = JSON.parse(fs.readFileSync(filename, "utf8"));
    if (report.schemaVersion !== 1 || report.reportType !== "validation-resources" || !Array.isArray(report.tests)) {
        throw new Error(`${filename} is not a validation resource report`);
    }
    return report;
}

function escapeCell(value) {
    return String(value).replaceAll("|", "\\|").replaceAll("\n", " ");
}

function numericValue(value) {
    if (typeof value === "number" && Number.isSafeInteger(value)) {
        return BigInt(value);
    }
    if (typeof value === "string" && /^\d+$/.test(value)) {
        return BigInt(value);
    }
    return null;
}

function formatBytes(value) {
    const number = Number(value);
    if (!Number.isFinite(number)) {
        return `${value} B`;
    }
    if (Math.abs(number) < 1024) {
        return `${number} B`;
    }
    return `${(number / (1024 * 1024)).toFixed(2)} MiB`;
}

function formatValue(name, value) {
    return byteMetrics.has(name) ? formatBytes(value) : String(value);
}

function formatRawValue(name, value) {
    const numeric = numericValue(value);
    return numeric === null ? "n/a" : formatValue(name, numeric);
}

function testKey(test) {
    return `${test.index}\u0000${test.title || ""}\u0000${test.referenceImage || ""}`;
}

function environmentDifferences(head, base) {
    const fields = ["os", "graphicsApi", "jsEngine", "configuration", "renderer", "vendorId", "deviceId"];
    return fields.filter((field) => head?.[field] !== base?.[field]);
}

function settingsDiffer(head, base) {
    return JSON.stringify(head || {}) !== JSON.stringify(base || {});
}

function testOrderDiffers(head, base) {
    const headKeys = (head || []).map(testKey);
    const baseKeys = (base || []).map(testKey);
    if (headKeys.length !== baseKeys.length || headKeys.every((key, index) => key === baseKeys[index])) {
        return false;
    }
    return headKeys.slice().sort().every((key, index) => key === baseKeys.slice().sort()[index]);
}

function unavailableReasons(report) {
    const reasons = new Map();
    for (const test of report.tests.filter((entry) => !entry.resources)) {
        const reason = test.reason || "no reason recorded";
        reasons.set(reason, (reasons.get(reason) || 0) + 1);
    }
    return Array.from(reasons, ([reason, count]) => `${count}× ${reason}`);
}

function changedMetrics(head, base) {
    if (!head && !base) {
        return [];
    }
    if (!head) {
        return ["snapshot unavailable"];
    }
    if (!base) {
        return ["snapshot became available"];
    }
    const changes = [];
    for (const name of resourceMetrics) {
        if (head[name] === base[name]) {
            continue;
        }
        const headValue = numericValue(head?.[name]);
        const baseValue = numericValue(base?.[name]);
        if (headValue === null || baseValue === null) {
            changes.push(`${name} ${formatRawValue(name, base[name])} → ${formatRawValue(name, head[name])}`);
            continue;
        }
        if (headValue === baseValue) {
            continue;
        }
        const delta = headValue - baseValue;
        changes.push(`${name} ${delta > 0 ? "+" : ""}${formatValue(name, delta)}`);
    }
    return changes;
}

function snapshotScore(test) {
    const resources = test.resources || {};
    const gpu = numericValue(resources.gpuMemoryUsed);
    if (gpu !== null && gpu >= 0) {
        return gpu;
    }
    return (numericValue(resources.textureMemoryUsed) || 0n) +
        (numericValue(resources.renderTargetMemoryUsed) || 0n);
}

function buildCurrentTable(report) {
    const snapshots = report.tests.filter((test) => test.resources);
    const rows = snapshots.sort((left, right) => {
        const a = snapshotScore(left);
        const b = snapshotScore(right);
        return a === b ? left.index - right.index : a > b ? -1 : 1;
    }).slice(0, 20);
    const lines = [
        "### Largest resource snapshots",
        "",
        "| Test | Programs | Shaders | Textures | Buffers | Texture + RT | GPU used |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: |",
    ];
    for (const test of rows) {
        const resources = test.resources;
        const buffers = ["numDynamicIndexBuffers", "numDynamicVertexBuffers", "numIndexBuffers", "numVertexBuffers"]
            .map((name) => numericValue(resources[name]) || 0n)
            .reduce((sum, value) => sum + value, 0n);
        const textureAndRt = (numericValue(resources.textureMemoryUsed) || 0n) +
            (numericValue(resources.renderTargetMemoryUsed) || 0n);
        const gpuUsed = numericValue(resources.gpuMemoryUsed);
        lines.push(`| ${escapeCell(`${test.index}: ${test.title || "(untitled)"}`)} | ${resources.numPrograms ?? "n/a"} | ${resources.numShaders ?? "n/a"} | ${resources.numTextures ?? "n/a"} | ${buffers} | ${formatBytes(textureAndRt)} | ${gpuUsed === null || gpuUsed < 0 ? "n/a" : formatBytes(gpuUsed)} |`);
    }
    return lines;
}

function buildComparison(head, base) {
    const baseTests = new Map(base.tests.map((test) => [testKey(test), test]));
    const rows = [];
    for (const test of head.tests) {
        const baseline = baseTests.get(testKey(test));
        baseTests.delete(testKey(test));
        if (!baseline) {
            rows.push([test, "added"]);
            continue;
        }
        const changes = changedMetrics(test.resources, baseline.resources);
        if (changes.length > 0) {
            rows.push([test, changes.join(", ")]);
        }
    }
    for (const test of baseTests.values()) {
        rows.push([test, "removed"]);
    }

    const lines = [
        "### Changes from baseline",
        "",
        `${rows.length} of ${Math.max(head.tests.length, base.tests.length)} test entries changed.`,
        "",
    ];
    if (rows.length === 0) {
        lines.push("No recorded resource value changed.");
        return lines;
    }
    lines.push("| Test | Change |", "| --- | --- |");
    for (const [test, change] of rows.slice(0, 100)) {
        lines.push(`| ${escapeCell(`${test.index}: ${test.title || "(untitled)"}`)} | ${escapeCell(change)} |`);
    }
    if (rows.length > 100) {
        lines.push("", `${rows.length - 100} additional changed entries were omitted from this summary.`);
    }
    return lines;
}

export function buildMarkdown(head, base = null) {
    const environment = head.environment || {};
    const ready = head.tests.filter((test) => test.resources).length;
    const lines = [
        "## Babylon Native validation resource report",
        "",
        `Revision: \`${head.revision || "unknown"}\``,
        "",
        `Environment: ${escapeCell(environment.os || "unknown")} · ${escapeCell(environment.graphicsApi || "unknown")} · ${escapeCell(environment.renderer || "unknown")} · ${escapeCell(environment.jsEngine || "unknown")} · ${escapeCell(environment.configuration || "unknown")}`,
        "",
        `Snapshots: ${ready}/${head.tests.length}.`,
        "",
        "> Advisory only. Resource changes never fail validation. Compare only reports with the same environment, selection, and test order.",
    ];
    if (head.unavailableReason) {
        lines.push("", `> Resource sampling warning: ${escapeCell(head.unavailableReason)}`);
    }
    const missingReasons = unavailableReasons(head);
    if (missingReasons.length > 0) {
        lines.push("", `> Missing snapshot reasons: ${escapeCell(missingReasons.join("; "))}`);
    }
    if (base) {
        const differences = environmentDifferences(environment, base.environment || {});
        if (differences.length > 0) {
            lines.push("", `> Warning: base and head environments differ (${differences.join(", ")}).`);
        }
        if (settingsDiffer(head.settings, base.settings)) {
            lines.push("", "> Warning: base and head test selections differ.");
        }
        if (testOrderDiffers(head.tests, base.tests)) {
            lines.push("", "> Warning: base and head test execution order differs.");
        }
        lines.push("", ...buildComparison(head, base), "", `Compared with base revision \`${base.revision || "unknown"}\`.`);
    } else {
        lines.push("", ...buildCurrentTable(head));
    }
    return `${lines.join("\n")}\n`;
}

if (process.argv[1] && pathToFileURL(path.resolve(process.argv[1])).href === import.meta.url) {
    const options = parseArguments(process.argv.slice(2));
    if (options) {
        try {
            const head = readReport(options.head);
            const base = options.base ? readReport(options.base) : null;
            const markdown = buildMarkdown(head, base);
            process.stdout.write(markdown);
            if (options.output) {
                fs.mkdirSync(path.dirname(path.resolve(options.output)), { recursive: true });
                fs.writeFileSync(options.output, markdown);
            }
        } catch (error) {
            console.error(error instanceof Error ? error.message : String(error));
            process.exitCode = 1;
        }
    }
}
