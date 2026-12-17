import { readFile, readdir } from "node:fs/promises";
import { basename, resolve } from "node:path";
import { pathToFileURL } from "node:url";
import { inflateRawSync } from "node:zlib";

export const MARKER = "<!-- babylonnative-binary-size -->";
export const MAX_COMMENT_BYTES = 30_000;
export const MAX_REPORT_BYTES = 512 * 1024;
const MAX_ARTIFACT_BYTES = 2 * 1024 * 1024;
const MAX_ARTIFACTS = 20;
const MAX_ARCHIVE_ENTRIES = 100;
const MAX_REPORTS = 20;
const MAX_BINARIES = 32;
const MAX_MISSING = 32;
const MAX_STRING = 300;
const MAX_BINARY_BYTES = 1_000_000_000_000;
const MAX_API_PAGES = 10;

const thresholds = {
    noticePercent: 1,
    noticeBytes: 64 * 1024,
    scrutinyPercent: 5,
    scrutinyBytes: 1024 * 1024,
};

class InputError extends Error {}

function isRecord(value) {
    return value !== null && typeof value === "object" && !Array.isArray(value);
}

function requireRecord(value, label) {
    if (!isRecord(value)) {
        throw new InputError(`${label} must be an object.`);
    }
    return value;
}

function requireString(value, label, max = MAX_STRING) {
    if (typeof value !== "string" || value.length === 0 || value.length > max) {
        throw new InputError(`${label} must be a non-empty string of at most ${max} characters.`);
    }
    return value;
}

function requireInteger(value, label, maximum = Number.MAX_SAFE_INTEGER) {
    if (!Number.isSafeInteger(value) || value < 0 || value > maximum) {
        throw new InputError(`${label} must be a non-negative safe integer no greater than ${maximum}.`);
    }
    return value;
}

function requireSha(value, label) {
    const sha = requireString(value, label, 64).toLowerCase();
    if (!/^[0-9a-f]{40,64}$/.test(sha)) {
        throw new InputError(`${label} is not a full commit SHA.`);
    }
    return sha;
}

function escapeMarkdown(value) {
    const normalized = value
        .replace(/\p{C}/gu, " ")
        .replace(/\s+/g, " ")
        .trim();
    const html = normalized.replace(/[&<>]/g, (character) => ({
        "&": "&amp;",
        "<": "&lt;",
        ">": "&gt;",
    })[character]);
    return html.replace(/[\\|@#`*_~[\]()!:]/g, (character) => ({
        "\\": "&#92;",
        "|": "&#124;",
        "@": "&#64;",
        "#": "&#35;",
        "`": "&#96;",
        "*": "&#42;",
        "_": "&#95;",
        "~": "&#126;",
        "[": "&#91;",
        "]": "&#93;",
        "(": "&#40;",
        ")": "&#41;",
        "!": "&#33;",
        ":": "&#58;",
    })[character]);
}

function formatBytes(value, signed = false) {
    const sign = value < 0 ? "-" : signed && value > 0 ? "+" : "";
    const absolute = Math.abs(value);
    if (absolute >= 1024 * 1024) {
        return `${sign}${(absolute / (1024 * 1024)).toFixed(2)} MiB`;
    }
    if (absolute >= 1024) {
        return `${sign}${(absolute / 1024).toFixed(1)} KiB`;
    }
    return `${sign}${absolute} B`;
}

function classify(delta, percent) {
    const absolutePercent = percent === null ? 0 : Math.abs(percent);
    const absoluteBytes = Math.abs(delta);
    if (absolutePercent >= thresholds.scrutinyPercent || absoluteBytes >= thresholds.scrutinyBytes) {
        return delta > 0 ? "scrutiny" : "large shrink";
    }
    if (absolutePercent >= thresholds.noticePercent || absoluteBytes >= thresholds.noticeBytes) {
        return "notice";
    }
    return "ok";
}

export function validateReport(value, expectedHeadSha, artifactName = "artifact") {
    const report = requireRecord(value, artifactName);
    const base = requireRecord(report.base, `${artifactName}.base`);
    const head = requireRecord(report.head, `${artifactName}.head`);
    const baseSha = requireSha(base.sha, `${artifactName}.base.sha`);
    const headSha = requireSha(head.sha, `${artifactName}.head.sha`);
    if (headSha !== expectedHeadSha) {
        throw new InputError(`${artifactName} reports a different head commit.`);
    }

    const configuration = requireString(report.configuration, `${artifactName}.configuration`);
    if (!Array.isArray(report.binaries) || report.binaries.length > MAX_BINARIES) {
        throw new InputError(`${artifactName}.binaries must contain at most ${MAX_BINARIES} entries.`);
    }

    const binaries = report.binaries.map((item, index) => {
        const binary = requireRecord(item, `${artifactName}.binaries[${index}]`);
        const baseData = requireRecord(binary.base, `${artifactName}.binaries[${index}].base`);
        const headData = requireRecord(binary.head, `${artifactName}.binaries[${index}].head`);
        const baseSize = requireInteger(baseData.size, `${artifactName}.binaries[${index}].base.size`, MAX_BINARY_BYTES);
        const headSize = requireInteger(headData.size, `${artifactName}.binaries[${index}].head.size`, MAX_BINARY_BYTES);
        const delta = headSize - baseSize;
        const percent = baseSize === 0 ? null : (100 * delta) / baseSize;
        return {
            name: requireString(binary.name, `${artifactName}.binaries[${index}].name`),
            baseSize,
            headSize,
            delta,
            percent,
            level: classify(delta, percent),
        };
    });

    const missingInput = report.missing === undefined ? [] : report.missing;
    if (!Array.isArray(missingInput) || missingInput.length > MAX_MISSING) {
        throw new InputError(`${artifactName}.missing must contain at most ${MAX_MISSING} entries.`);
    }
    const missing = missingInput.map((item, index) => {
        const entry = requireRecord(item, `${artifactName}.missing[${index}]`);
        const side = requireString(entry.side, `${artifactName}.missing[${index}].side`, 8);
        if (side !== "base" && side !== "head") {
            throw new InputError(`${artifactName}.missing[${index}].side must be base or head.`);
        }
        return {
            name: requireString(entry.name, `${artifactName}.missing[${index}].name`),
            side,
        };
    });

    if (binaries.length === 0 && missing.length === 0) {
        throw new InputError(`${artifactName} contains no binary results.`);
    }

    return { artifactName, configuration, baseSha, headSha, binaries, missing };
}

function renderReport(report) {
    const lines = [
        `### ${escapeMarkdown(report.configuration)}`,
        "",
        "| Binary | Base | Head | Change | Result |",
        "|---|---:|---:|---:|---|",
    ];
    for (const binary of report.binaries) {
        const percent = binary.percent === null
            ? "new"
            : `${binary.percent >= 0 ? "+" : ""}${binary.percent.toFixed(2)}%`;
        lines.push(
            `| ${escapeMarkdown(binary.name)} | ${formatBytes(binary.baseSize)} | ${formatBytes(binary.headSize)} | ${formatBytes(binary.delta, true)} (${percent}) | ${binary.level} |`,
        );
    }
    for (const missing of report.missing) {
        lines.push(`| ${escapeMarkdown(missing.name)} |  |  | missing in ${missing.side} | check output |`);
    }
    return lines.join("\n");
}

export function renderComment({ reports, errors, source }) {
    const shortSha = source.headSha.slice(0, 12);
    const conclusion = escapeMarkdown(source.conclusion || "unknown");
    const lines = [
        MARKER,
        "## Binary size",
        "",
        `Advisory results for commit \`${shortSha}\` from the [Binary Size run](${source.runUrl}) (conclusion: ${conclusion}).`,
        "",
    ];

    if (reports.length === 0) {
        lines.push("No valid binary-size report was produced for this run.");
    } else {
        for (const report of reports.slice(0, MAX_REPORTS)) {
            const rendered = renderReport(report);
            const candidate = [...lines, rendered, ""].join("\n");
            if (Buffer.byteLength(candidate, "utf8") > MAX_COMMENT_BYTES - 1_000) {
                lines.push("_Additional reports were omitted to keep this comment bounded._");
                break;
            }
            lines.push(rendered, "");
        }
    }

    if (errors.length > 0) {
        lines.push("<details><summary>Skipped report data</summary>", "");
        for (const error of errors.slice(0, 10)) {
            lines.push(`- ${escapeMarkdown(error).slice(0, 500)}`);
        }
        if (errors.length > 10) {
            lines.push(`- ${errors.length - 10} additional error(s) omitted`);
        }
        lines.push("", "</details>", "");
    }

    lines.push("Artifact contents are validated and rendered as text; use the workflow run for full report artifacts.");
    let body = `${lines.join("\n").trim()}\n`;
    if (Buffer.byteLength(body, "utf8") > MAX_COMMENT_BYTES) {
        const suffix = "\n\n_Comment truncated._\n";
        const limit = MAX_COMMENT_BYTES - Buffer.byteLength(suffix, "utf8");
        body = `${Buffer.from(body, "utf8").subarray(0, limit).toString("utf8").replace(/\uFFFD$/, "")}${suffix}`;
    }
    return body;
}

let crcTable;
function crc32(buffer) {
    if (!crcTable) {
        crcTable = Array.from({ length: 256 }, (_, value) => {
            let crc = value;
            for (let bit = 0; bit < 8; ++bit) {
                crc = (crc & 1) !== 0 ? 0xedb88320 ^ (crc >>> 1) : crc >>> 1;
            }
            return crc >>> 0;
        });
    }
    let crc = 0xffffffff;
    for (const byte of buffer) {
        crc = crcTable[(crc ^ byte) & 0xff] ^ (crc >>> 8);
    }
    return (crc ^ 0xffffffff) >>> 0;
}

function findEndOfCentralDirectory(zip) {
    const minimum = Math.max(0, zip.length - 65_557);
    for (let offset = zip.length - 22; offset >= minimum; --offset) {
        if (zip.readUInt32LE(offset) === 0x06054b50) {
            const commentLength = zip.readUInt16LE(offset + 20);
            if (offset + 22 + commentLength === zip.length) {
                return offset;
            }
        }
    }
    throw new InputError("Artifact is not a supported ZIP archive.");
}

export function readReportFromZip(zip, artifactName = "artifact") {
    if (!Buffer.isBuffer(zip) || zip.length === 0 || zip.length > MAX_ARTIFACT_BYTES) {
        throw new InputError(`${artifactName} archive exceeds the ${MAX_ARTIFACT_BYTES}-byte limit.`);
    }

    const endOffset = findEndOfCentralDirectory(zip);
    const disk = zip.readUInt16LE(endOffset + 4);
    const directoryDisk = zip.readUInt16LE(endOffset + 6);
    const diskEntries = zip.readUInt16LE(endOffset + 8);
    const totalEntries = zip.readUInt16LE(endOffset + 10);
    const directorySize = zip.readUInt32LE(endOffset + 12);
    const directoryOffset = zip.readUInt32LE(endOffset + 16);
    if (disk !== 0 || directoryDisk !== 0 || diskEntries !== totalEntries || totalEntries > MAX_ARCHIVE_ENTRIES) {
        throw new InputError(`${artifactName} uses an unsupported ZIP layout.`);
    }
    if (directoryOffset + directorySize > endOffset) {
        throw new InputError(`${artifactName} has an invalid ZIP directory.`);
    }

    let offset = directoryOffset;
    let reportText;
    for (let index = 0; index < totalEntries; ++index) {
        if (offset + 46 > zip.length || zip.readUInt32LE(offset) !== 0x02014b50) {
            throw new InputError(`${artifactName} has an invalid ZIP entry.`);
        }
        const flags = zip.readUInt16LE(offset + 8);
        const method = zip.readUInt16LE(offset + 10);
        const expectedCrc = zip.readUInt32LE(offset + 16);
        const compressedSize = zip.readUInt32LE(offset + 20);
        const uncompressedSize = zip.readUInt32LE(offset + 24);
        const nameLength = zip.readUInt16LE(offset + 28);
        const extraLength = zip.readUInt16LE(offset + 30);
        const commentLength = zip.readUInt16LE(offset + 32);
        const localOffset = zip.readUInt32LE(offset + 42);
        const nextOffset = offset + 46 + nameLength + extraLength + commentLength;
        if (nextOffset > zip.length || compressedSize === 0xffffffff || uncompressedSize === 0xffffffff || localOffset === 0xffffffff) {
            throw new InputError(`${artifactName} uses unsupported ZIP64 data.`);
        }
        const name = zip.subarray(offset + 46, offset + 46 + nameLength).toString("utf8").replace(/\\/g, "/");
        offset = nextOffset;

        if (basename(name) !== "report.json") {
            continue;
        }
        if (reportText !== undefined) {
            throw new InputError(`${artifactName} contains more than one report.json.`);
        }
        if ((flags & 1) !== 0 || ![0, 8].includes(method)) {
            throw new InputError(`${artifactName} uses unsupported ZIP encryption or compression.`);
        }
        if (compressedSize > MAX_REPORT_BYTES || uncompressedSize > MAX_REPORT_BYTES) {
            throw new InputError(`${artifactName}/report.json exceeds the ${MAX_REPORT_BYTES}-byte limit.`);
        }
        if (localOffset + 30 > zip.length || zip.readUInt32LE(localOffset) !== 0x04034b50) {
            throw new InputError(`${artifactName} has an invalid local ZIP entry.`);
        }
        const localNameLength = zip.readUInt16LE(localOffset + 26);
        const localExtraLength = zip.readUInt16LE(localOffset + 28);
        const dataOffset = localOffset + 30 + localNameLength + localExtraLength;
        if (dataOffset + compressedSize > zip.length) {
            throw new InputError(`${artifactName} has a truncated report.json.`);
        }
        const compressed = zip.subarray(dataOffset, dataOffset + compressedSize);
        const contents = method === 0
            ? Buffer.from(compressed)
            : inflateRawSync(compressed, { maxOutputLength: MAX_REPORT_BYTES });
        if (contents.length !== uncompressedSize || crc32(contents) !== expectedCrc) {
            throw new InputError(`${artifactName}/report.json failed its size or checksum check.`);
        }
        reportText = contents.toString("utf8");
    }

    if (reportText === undefined) {
        throw new InputError(`${artifactName} does not contain report.json.`);
    }
    return reportText;
}

function parseReportText(text, artifactName, expectedHeadSha) {
    if (Buffer.byteLength(text, "utf8") > MAX_REPORT_BYTES) {
        throw new InputError(`${artifactName}/report.json exceeds the ${MAX_REPORT_BYTES}-byte limit.`);
    }
    let parsed;
    try {
        parsed = JSON.parse(text);
    } catch {
        throw new InputError(`${artifactName}/report.json is not valid JSON.`);
    }
    return validateReport(parsed, expectedHeadSha, artifactName);
}

class GitHubApi {
    constructor(token) {
        this.token = requireString(token, "GITHUB_TOKEN", 1_000);
    }

    async request(path, { method = "GET", body, binary = false } = {}) {
        const url = path.startsWith("https://api.github.com/") ? path : `https://api.github.com${path}`;
        if (!url.startsWith("https://api.github.com/")) {
            throw new InputError("Refusing a non-GitHub API URL.");
        }
        const response = await fetch(url, {
            method,
            redirect: "follow",
            headers: {
                Accept: "application/vnd.github+json",
                Authorization: `Bearer ${this.token}`,
                "User-Agent": "BabylonNative-binary-size-comment",
                "X-GitHub-Api-Version": "2022-11-28",
                ...(body === undefined ? {} : { "Content-Type": "application/json" }),
            },
            body: body === undefined ? undefined : JSON.stringify(body),
        });
        if (!response.ok) {
            const message = (await response.text()).slice(0, 500);
            throw new Error(`GitHub API ${method} ${path} failed (${response.status}): ${message}`);
        }
        if (binary) {
            const length = Number(response.headers.get("content-length") || 0);
            if (length > MAX_ARTIFACT_BYTES) {
                throw new InputError(`Artifact download exceeds the ${MAX_ARTIFACT_BYTES}-byte limit.`);
            }
            if (!response.body) {
                return Buffer.alloc(0);
            }
            const reader = response.body.getReader();
            const chunks = [];
            let total = 0;
            while (true) {
                const { done, value } = await reader.read();
                if (done) {
                    return Buffer.concat(chunks, total);
                }
                total += value.byteLength;
                if (total > MAX_ARTIFACT_BYTES) {
                    await reader.cancel();
                    throw new InputError(`Artifact download exceeds the ${MAX_ARTIFACT_BYTES}-byte limit.`);
                }
                chunks.push(Buffer.from(value));
            }
        }
        return response.status === 204 ? null : response.json();
    }
}

async function findPullRequest(api, repository, headSha, baseRef) {
    const matches = [];
    for (let page = 1; page <= MAX_API_PAGES; ++page) {
        const pulls = await api.request(
            `/repos/${repository}/pulls?state=open&base=${encodeURIComponent(baseRef)}&sort=updated&direction=desc&per_page=100&page=${page}`,
        );
        if (!Array.isArray(pulls)) {
            throw new Error("The pull-request API returned an unexpected response.");
        }
        matches.push(...pulls.filter((pull) =>
            isRecord(pull)
            && isRecord(pull.base)
            && isRecord(pull.base.repo)
            && pull.base.repo.full_name === repository
            && isRecord(pull.head)
            && typeof pull.head.sha === "string"
            && pull.head.sha.toLowerCase() === headSha,
        ));
        if (pulls.length < 100) {
            break;
        }
    }
    if (matches.length !== 1) {
        return null;
    }
    return requireInteger(matches[0].number, "pull request number");
}

async function loadLiveReports(api, repository, runId, headSha) {
    const response = await api.request(`/repos/${repository}/actions/runs/${runId}/artifacts?per_page=100`);
    const artifactList = requireRecord(response, "artifact list");
    const totalCount = requireInteger(artifactList.total_count, "artifact total", 10_000);
    if (totalCount > 100) {
        throw new InputError("The workflow run produced more than 100 artifacts.");
    }
    if (!Array.isArray(artifactList.artifacts)) {
        throw new InputError("The workflow artifact list is invalid.");
    }
    const artifacts = artifactList.artifacts
        .filter((artifact) => isRecord(artifact) && typeof artifact.name === "string" && artifact.name.startsWith("binary-size"))
        .sort((left, right) => left.name < right.name ? -1 : left.name > right.name ? 1 : 0);
    if (artifacts.length > MAX_ARTIFACTS) {
        throw new InputError(`The run has more than ${MAX_ARTIFACTS} binary-size artifacts.`);
    }

    const reports = [];
    const errors = [];
    for (const artifact of artifacts) {
        try {
            const name = requireString(artifact.name, "artifact.name", 200);
            if (artifact.expired === true) {
                throw new InputError(`${name} has expired.`);
            }
            requireInteger(artifact.size_in_bytes, `${name}.size_in_bytes`, MAX_ARTIFACT_BYTES);
            const url = requireString(artifact.archive_download_url, `${name}.archive_download_url`, 1_000);
            const zip = await api.request(url, { binary: true });
            reports.push(parseReportText(readReportFromZip(zip, name), name, headSha));
        } catch (error) {
            errors.push(error instanceof Error ? error.message : "Unknown artifact error.");
        }
    }
    return { reports, errors };
}

async function listIssueComments(api, repository, pullNumber) {
    const comments = [];
    for (let page = 1; page <= MAX_API_PAGES; ++page) {
        const batch = await api.request(`/repos/${repository}/issues/${pullNumber}/comments?per_page=100&page=${page}`);
        if (!Array.isArray(batch)) {
            throw new Error("The issue comments API returned an unexpected response.");
        }
        comments.push(...batch);
        if (batch.length < 100) {
            break;
        }
    }
    return comments;
}

export function pullMatchesSource(value, repository, baseRef, expectedHeadSha) {
    const pull = requireRecord(value, "pull request");
    const head = requireRecord(pull.head, "pull request head");
    const base = requireRecord(pull.base, "pull request base");
    const baseRepository = requireRecord(base.repo, "pull request base repository");
    return pull.state === "open"
        && requireSha(head.sha, "pull request head SHA") === expectedHeadSha
        && base.ref === baseRef
        && baseRepository.full_name === repository;
}

async function updateStickyComment(api, repository, pullNumber, body, expectedHeadSha, expectedBaseRef) {
    const comments = await listIssueComments(api, repository, pullNumber);
    const existing = comments
        .filter((comment) =>
            isRecord(comment)
            && typeof comment.body === "string"
            && comment.body.includes(MARKER)
            && isRecord(comment.user)
            && comment.user.login === "github-actions[bot]",
        )
        .sort((left, right) => right.id - left.id)[0];
    const pull = await api.request(`/repos/${repository}/pulls/${pullNumber}`);
    if (!pullMatchesSource(pull, repository, expectedBaseRef, expectedHeadSha)) {
        console.log("The pull request head, state, repository, or base changed; skipping the stale report.");
        return;
    }
    if (existing) {
        await api.request(`/repos/${repository}/issues/comments/${requireInteger(existing.id, "comment id")}`, {
            method: "PATCH",
            body: { body },
        });
        console.log(`Updated binary-size comment on pull request ${pullNumber}.`);
    } else {
        await api.request(`/repos/${repository}/issues/${pullNumber}/comments`, {
            method: "POST",
            body: { body },
        });
        console.log(`Created binary-size comment on pull request ${pullNumber}.`);
    }
}

function sourceFromEvent(event, repository) {
    const workflowRun = requireRecord(event.workflow_run, "workflow_run");
    if (workflowRun.name !== "Binary Size" || workflowRun.event !== "pull_request") {
        throw new InputError("This workflow only accepts pull-request runs of Binary Size.");
    }
    const eventRepository = requireRecord(event.repository, "repository");
    if (eventRepository.full_name !== repository) {
        throw new InputError("The workflow event repository does not match GITHUB_REPOSITORY.");
    }
    const runId = requireInteger(workflowRun.id, "workflow_run.id");
    return {
        repository,
        runId,
        headSha: requireSha(workflowRun.head_sha, "workflow_run.head_sha"),
        conclusion: requireString(workflowRun.conclusion || "unknown", "workflow_run.conclusion", 30),
        runUrl: `https://github.com/${repository}/actions/runs/${runId}`,
        baseRef: requireString(eventRepository.default_branch, "repository.default_branch", 200),
    };
}

async function findReportFiles(directory) {
    const files = [];
    for (const entry of await readdir(directory, { withFileTypes: true })) {
        const path = resolve(directory, entry.name);
        if (entry.isDirectory()) {
            files.push(...await findReportFiles(path));
        } else if (entry.isFile() && entry.name === "report.json") {
            files.push(path);
        }
    }
    return files;
}

async function loadDryRunReports(options, headSha) {
    const reports = [];
    const errors = [];
    for (const zipPath of options.artifactZips) {
        try {
            const name = basename(zipPath, ".zip");
            const zip = await readFile(zipPath);
            reports.push(parseReportText(readReportFromZip(zip, name), name, headSha));
        } catch (error) {
            errors.push(error instanceof Error ? error.message : "Unknown artifact error.");
        }
    }
    if (options.artifactsDir) {
        for (const path of await findReportFiles(options.artifactsDir)) {
            try {
                const name = basename(resolve(path, ".."));
                reports.push(parseReportText(await readFile(path, "utf8"), name, headSha));
            } catch (error) {
                errors.push(error instanceof Error ? error.message : "Unknown report error.");
            }
        }
    }
    return { reports, errors };
}

function parseArguments(argv) {
    const options = { artifactZips: [] };
    for (let index = 0; index < argv.length; ++index) {
        const argument = argv[index];
        if (argument === "--dry-run") {
            options.dryRun = true;
        } else if (argument === "--artifact-zip") {
            options.artifactZips.push(argv[++index]);
        } else if (argument === "--artifacts-dir") {
            options.artifactsDir = argv[++index];
        } else if (argument === "--head-sha") {
            options.headSha = argv[++index];
        } else if (argument === "--run-id") {
            options.runId = argv[++index];
        } else if (argument === "--repository") {
            options.repository = argv[++index];
        } else if (argument === "--conclusion") {
            options.conclusion = argv[++index];
        } else {
            throw new InputError(`Unknown or incomplete argument: ${argument}`);
        }
    }
    return options;
}

async function main() {
    const options = parseArguments(process.argv.slice(2));
    if (options.dryRun) {
        const repository = options.repository || "BabylonJS/BabylonNative";
        const runId = requireInteger(Number(options.runId), "--run-id");
        const headSha = requireSha(options.headSha, "--head-sha");
        const { reports, errors } = await loadDryRunReports(options, headSha);
        process.stdout.write(renderComment({
            reports,
            errors,
            source: {
                headSha,
                conclusion: options.conclusion || "success",
                runUrl: `https://github.com/${repository}/actions/runs/${runId}`,
            },
        }));
        return;
    }

    const repository = requireString(process.env.GITHUB_REPOSITORY, "GITHUB_REPOSITORY", 200);
    if (!/^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(repository)) {
        throw new InputError("GITHUB_REPOSITORY is invalid.");
    }
    const event = JSON.parse(await readFile(requireString(process.env.GITHUB_EVENT_PATH, "GITHUB_EVENT_PATH", 1_000), "utf8"));
    const source = sourceFromEvent(event, repository);
    const api = new GitHubApi(process.env.GITHUB_TOKEN);
    const pullNumber = await findPullRequest(api, repository, source.headSha, source.baseRef);
    if (pullNumber === null) {
        console.log("No unique open pull request currently points at the completed run's head SHA; skipping.");
        return;
    }
    let reports;
    let errors;
    try {
        ({ reports, errors } = await loadLiveReports(api, repository, source.runId, source.headSha));
    } catch (error) {
        if (!(error instanceof InputError)) {
            throw error;
        }
        reports = [];
        errors = [error.message];
    }
    const body = renderComment({ reports, errors, source });
    await updateStickyComment(api, repository, pullNumber, body, source.headSha, source.baseRef);
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
    main().catch((error) => {
        console.error(error instanceof Error ? error.stack : error);
        process.exitCode = 1;
    });
}
