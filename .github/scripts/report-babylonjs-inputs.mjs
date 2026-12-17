import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { readFileSync, readdirSync, mkdirSync, writeFileSync, appendFileSync } from "node:fs";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const scriptDirectory = dirname(fileURLToPath(import.meta.url));
const repositoryRoot = resolve(scriptDirectory, "..", "..");

function parseArguments() {
    const options = {
        bundleSource: "Apps/package-lock.json (installed by CMake with npm install)",
        output: undefined,
    };

    for (let index = 2; index < process.argv.length; ++index) {
        const argument = process.argv[index];
        if (argument === "--bundle-source" && process.argv[index + 1]) {
            options.bundleSource = process.argv[++index];
        } else if (argument.startsWith("--bundle-source=")) {
            options.bundleSource = argument.substring("--bundle-source=".length);
        } else if (argument === "--output" && process.argv[index + 1]) {
            options.output = process.argv[++index];
        } else if (argument.startsWith("--output=")) {
            options.output = argument.substring("--output=".length);
        }
    }

    return options;
}

function markdown(value) {
    return String(value).replaceAll("|", "\\|").replaceAll("\n", " ");
}

function sha256(path) {
    return createHash("sha256").update(readFileSync(path)).digest("hex");
}

function gitObject(relativePath) {
    try {
        return execFileSync("git", ["rev-parse", `HEAD:${relativePath}`], {
            cwd: repositoryRoot,
            encoding: "utf8",
            stdio: ["ignore", "pipe", "ignore"],
        }).trim();
    } catch {
        return "unavailable";
    }
}

function gitRevision() {
    try {
        return execFileSync("git", ["rev-parse", "HEAD"], {
            cwd: repositoryRoot,
            encoding: "utf8",
            stdio: ["ignore", "pipe", "ignore"],
        }).trim();
    } catch {
        return "unavailable";
    }
}

function bundleVersion() {
    const bundlePath = resolve(repositoryRoot, "Apps", "node_modules", "babylonjs", "babylon.es5.js");
    const contents = readFileSync(bundlePath, "utf8");
    const match = contents.match(/_CdnVersion\s*=\s*["']([^"']+)["']/);
    return match ? match[1] : "unavailable";
}

function buildReport(bundleSource) {
    const appsDirectory = resolve(repositoryRoot, "Apps");
    const packageManifest = JSON.parse(readFileSync(resolve(appsDirectory, "package.json"), "utf8"));
    const packageNames = Object.keys(packageManifest.dependencies)
        .filter((name) => name === "babylonjs" || name.startsWith("babylonjs-"))
        .sort();
    const packageRows = packageNames.map((name) => {
        try {
            const installed = JSON.parse(readFileSync(resolve(appsDirectory, "node_modules", name, "package.json"), "utf8"));
            return `| \`${markdown(name)}\` | \`${markdown(packageManifest.dependencies[name])}\` | \`${markdown(installed.version)}\` |`;
        } catch (error) {
            return `| \`${markdown(name)}\` | \`${markdown(packageManifest.dependencies[name])}\` | unavailable (${markdown(error.code || error.message)}) |`;
        }
    });

    const configRelativePath = "Apps/Playground/Scripts/config.json";
    const configPath = resolve(repositoryRoot, ...configRelativePath.split("/"));
    const config = JSON.parse(readFileSync(configPath, "utf8"));
    const referenceRelativePath = "Apps/Playground/ReferenceImages";
    const referencePath = resolve(repositoryRoot, ...referenceRelativePath.split("/"));
    const referenceCount = readdirSync(referencePath, { withFileTypes: true }).filter((entry) => entry.isFile()).length;
    const revision = process.env.GITHUB_SHA || process.env.BUILD_SOURCEVERSION || gitRevision();

    return [
        "## Babylon.js test inputs",
        "",
        `- Bundle source: ${bundleSource}`,
        `- Core runtime bundle (\`BABYLON.Engine.Version\`): \`${bundleVersion()}\``,
        `- Source revision: \`${revision}\``,
        "",
        "| Package | Requested | Installed |",
        "| --- | --- | --- |",
        ...packageRows,
        "",
        "### Playground validation inputs",
        "",
        `- Scene catalog: \`${configRelativePath}\` → \`app:///Scripts/config.json\` (${config.tests.length} entries, SHA-256 \`${sha256(configPath)}\`).`,
        `- Reference images: \`${referenceRelativePath}\` → \`app:///ReferenceImages/<referenceImage>\` (${referenceCount} files, Git tree \`${gitObject(referenceRelativePath)}\`).`,
        "- Scene source: each catalog `playgroundId` names the exact snippet revision loaded from `https://playground.babylonjs.com`.",
        "",
    ].join("\n");
}

function publish(report, outputArgument) {
    let outputPath;
    if (outputArgument) {
        outputPath = resolve(repositoryRoot, outputArgument);
        mkdirSync(dirname(outputPath), { recursive: true });
        writeFileSync(outputPath, report, "utf8");
    }

    if (process.env.GITHUB_STEP_SUMMARY) {
        appendFileSync(process.env.GITHUB_STEP_SUMMARY, report, "utf8");
    }

    if (String(process.env.TF_BUILD).toLowerCase() === "true") {
        if (!outputPath) {
            const jobName = (process.env.SYSTEM_JOBIDENTIFIER || "job").replaceAll(/[^A-Za-z0-9_.-]/g, "-");
            outputPath = resolve(repositoryRoot, `babylonjs-inputs-${jobName}.md`);
            writeFileSync(outputPath, report, "utf8");
        }
        console.log(`##vso[task.uploadsummary]${outputPath}`);
    } else if (!process.env.GITHUB_STEP_SUMMARY && !outputPath) {
        process.stdout.write(report);
    }
}

const options = parseArguments();
try {
    publish(buildReport(options.bundleSource), options.output);
} catch (error) {
    console.warn(`Babylon.js input reporting is advisory and could not complete: ${error.stack || error}`);
}
