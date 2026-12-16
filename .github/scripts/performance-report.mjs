#!/usr/bin/env node

import fs from "node:fs";
import path from "node:path";

function usage() {
    console.error("Usage: node performance-report.mjs <head.json> [--base <base.json>] [--output <summary.md>]");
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
    if (report.schemaVersion !== 1 || !Array.isArray(report.scenes)) {
        throw new Error(`${filename} is not a runtime performance report`);
    }
    return report;
}

function metric(scene, name) {
    return scene?.metrics?.[name] || null;
}

function formatNumber(value, digits = 2) {
    return typeof value === "number" && Number.isFinite(value) ? value.toFixed(digits) : "n/a";
}

function formatMetric(value, unit) {
    if (!value) {
        return "n/a";
    }
    const cv = value.runToRunCvPercent;
    const suffix = unit ? ` ${unit}` : "";
    return `${formatNumber(value.median)}${suffix} (p90 ${formatNumber(value.p90)}, CV ${formatNumber(cv)}%)`;
}

function formatDelta(head, base) {
    if (!head || !base || base.median === 0) {
        return "—";
    }
    const delta = (head.median - base.median) * 100 / Math.abs(base.median);
    const sign = delta > 0 ? "+" : "";
    return `${sign}${formatNumber(delta)}% (base CV ${formatNumber(base.runToRunCvPercent)}%, head CV ${formatNumber(head.runToRunCvPercent)}%)`;
}

function escapeCell(value) {
    return String(value).replaceAll("|", "\\|").replaceAll("\n", " ");
}

function environmentDifferences(head, base) {
    const fields = ["os", "renderer", "vendorId", "deviceId", "jsEngine", "configuration", "width", "height"];
    return fields.filter((field) => head?.[field] !== base?.[field]);
}

function samplingDescription(settings) {
    return `${settings?.repeatRuns || "?"} runs × ${settings?.measuredFrames || "?"} measured frames after ${settings?.warmupFrames || 0} warm-up frames`;
}

function settingsDifferences(head, base) {
    const fields = ["repeatRuns", "measuredFrames", "warmupFrames", "sceneSource"];
    return fields.filter((field) => head?.[field] !== base?.[field]);
}

function rejectedGpuResults(report) {
    return (report?.scenes || []).reduce(
        (total, scene) => total + (scene.rejectedPreMeasurementGpuResults || 0),
        0);
}

function buildMarkdown(head, base) {
    const baseScenes = new Map((base?.scenes || []).map((scene) => [scene.name, scene]));
    const environment = head.environment || {};
    const settings = head.settings || {};
    const lines = [
        "## Babylon Native runtime performance report",
        "",
        `Revision: \`${head.revision || "unknown"}\``,
        "",
        `Environment: ${escapeCell(environment.os || "unknown")} · ${escapeCell(environment.renderer || environment.graphicsApi || "unknown")} · ${escapeCell(environment.jsEngine || "unknown")} · ${escapeCell(environment.configuration || "unknown")}`,
        "",
        `Head sampling: ${samplingDescription(settings)}.`,
    ];

    if (base) {
        lines.push(`Base sampling: ${samplingDescription(base.settings || {})}.`);
    }

    lines.push(
        "",
        "> Advisory only. Hosted runners commonly use software rasterizers on shared VMs. Treat absolute values as noisy and compare base/head only when collected on the same runner allocation.",
        "",
        `> bgfx GPU queries may complete late. Head rejected ${rejectedGpuResults(head)} pre-measurement GPU result(s).`);

    if (base) {
        lines.push(`> Base rejected ${rejectedGpuResults(base)} pre-measurement GPU result(s).`);
    }

    if (base) {
        const differences = environmentDifferences(environment, base.environment || {});
        if (differences.length > 0) {
            lines.push("", `> Warning: base and head environments differ (${differences.join(", ")}); their deltas are not directly comparable.`);
        }
        const samplingDifferences = settingsDifferences(settings, base.settings || {});
        if (samplingDifferences.length > 0) {
            lines.push("", `> Warning: base and head sampling settings differ (${samplingDifferences.join(", ")}); their deltas are not directly comparable.`);
        }
    }

    lines.push(
        "",
        "| Scene | CPU frame | GPU frame | Draw calls | CPU delta | GPU delta |",
        "| --- | ---: | ---: | ---: | ---: | ---: |");

    for (const scene of head.scenes) {
        const baseScene = baseScenes.get(scene.name);
        lines.push(`| ${escapeCell(scene.name)} | ${formatMetric(metric(scene, "cpuFrameMs"), "ms")} | ${formatMetric(metric(scene, "gpuFrameMs"), "ms")} | ${formatMetric(metric(scene, "drawCalls"), "")} | ${formatDelta(metric(scene, "cpuFrameMs"), metric(baseScene, "cpuFrameMs"))} | ${formatDelta(metric(scene, "gpuFrameMs"), metric(baseScene, "gpuFrameMs"))} |`);
    }

    if (base) {
        lines.push("", `Compared with base revision \`${base.revision || "unknown"}\`. No regression limit is enforced.`);
    }
    return `${lines.join("\n")}\n`;
}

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
