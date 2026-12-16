import assert from "node:assert/strict";
import { deflateRawSync } from "node:zlib";
import {
    MARKER,
    MAX_COMMENT_BYTES,
    MAX_REPORT_BYTES,
    pullMatchesSource,
    readReportFromZip,
    renderComment,
    validateReport,
} from "./binary-size-comment.mjs";

const headSha = "2".repeat(40);
const baseSha = "1".repeat(40);

function crc32(buffer) {
    const table = Array.from({ length: 256 }, (_, value) => {
        let crc = value;
        for (let bit = 0; bit < 8; ++bit) {
            crc = (crc & 1) !== 0 ? 0xedb88320 ^ (crc >>> 1) : crc >>> 1;
        }
        return crc >>> 0;
    });
    let crc = 0xffffffff;
    for (const byte of buffer) {
        crc = table[(crc ^ byte) & 0xff] ^ (crc >>> 8);
    }
    return (crc ^ 0xffffffff) >>> 0;
}

function makeZip(name, contents) {
    const fileName = Buffer.from(name);
    const plain = Buffer.from(contents);
    const compressed = deflateRawSync(plain);
    const crc = crc32(plain);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034b50, 0);
    local.writeUInt16LE(20, 4);
    local.writeUInt16LE(8, 8);
    local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(compressed.length, 18);
    local.writeUInt32LE(plain.length, 22);
    local.writeUInt16LE(fileName.length, 26);
    const central = Buffer.alloc(46);
    central.writeUInt32LE(0x02014b50, 0);
    central.writeUInt16LE(20, 4);
    central.writeUInt16LE(20, 6);
    central.writeUInt16LE(8, 10);
    central.writeUInt32LE(crc, 16);
    central.writeUInt32LE(compressed.length, 20);
    central.writeUInt32LE(plain.length, 24);
    central.writeUInt16LE(fileName.length, 28);
    const directoryOffset = local.length + fileName.length + compressed.length;
    const end = Buffer.alloc(22);
    end.writeUInt32LE(0x06054b50, 0);
    end.writeUInt16LE(1, 8);
    end.writeUInt16LE(1, 10);
    end.writeUInt32LE(central.length + fileName.length, 12);
    end.writeUInt32LE(directoryOffset, 16);
    return Buffer.concat([local, fileName, compressed, central, fileName, end]);
}

function report(overrides = {}) {
    return {
        configuration: "Test <!-- babylonnative-binary-size --> @team",
        base: { sha: baseSha },
        head: { sha: headSha },
        binaries: [{
            name: "lib@name|`x`![image](https://example.invalid).so",
            base: { size: 1024 },
            head: { size: 2048 },
        }],
        missing: [],
        ...overrides,
    };
}

const valid = validateReport(report(), headSha, "test");
assert.equal(valid.binaries[0].delta, 1024);
assert.equal(valid.binaries[0].level, "scrutiny");

assert.throws(
    () => validateReport(report({ head: { sha: "3".repeat(40) } }), headSha, "test"),
    /different head commit/,
);
assert.throws(
    () => validateReport(report({ binaries: Array(33).fill(report().binaries[0]) }), headSha, "test"),
    /at most 32/,
);

const zip = makeZip("nested/report.json", JSON.stringify(report()));
assert.deepEqual(JSON.parse(readReportFromZip(zip, "test")), report());
assert.throws(() => readReportFromZip(makeZip("other.json", "{}"), "test"), /does not contain report.json/);
const centralOffset = zip.indexOf(Buffer.from([0x50, 0x4b, 0x01, 0x02]));
const badChecksumZip = Buffer.from(zip);
badChecksumZip.writeUInt32LE(badChecksumZip.readUInt32LE(centralOffset + 16) ^ 0xffffffff, centralOffset + 16);
assert.throws(() => readReportFromZip(badChecksumZip, "test"), /checksum/);
const oversizedZip = Buffer.from(zip);
oversizedZip.writeUInt32LE(MAX_REPORT_BYTES + 1, centralOffset + 24);
assert.throws(() => readReportFromZip(oversizedZip, "test"), /exceeds/);

const body = renderComment({
    reports: [valid],
    errors: ["bad <artifact> @user [link](https://example.invalid)"],
    source: {
        headSha,
        conclusion: "success",
        runUrl: "https://github.com/BabylonJS/BabylonNative/actions/runs/1",
    },
});
assert.ok(body.startsWith(MARKER));
assert.equal(body.split(MARKER).length - 1, 1);
assert.ok(body.includes("lib&#64;name&#124;&#96;x&#96;&#33;&#91;image&#93;&#40;https&#58;//example.invalid&#41;.so"));
assert.ok(body.includes("bad &lt;artifact&gt; &#64;user"));
assert.ok(!body.includes("@user"));
assert.ok(!body.includes("](https://example.invalid)"));
assert.ok(Buffer.byteLength(body, "utf8") <= MAX_COMMENT_BYTES);

const large = validateReport(report({
    configuration: "large report",
    binaries: Array.from({ length: 32 }, (_, index) => ({
        name: `${index}-${"x".repeat(295)}`,
        base: { size: 1024 },
        head: { size: 2048 },
    })),
}), headSha, "large");
const boundedBody = renderComment({
    reports: Array(20).fill(large),
    errors: [],
    source: {
        headSha,
        conclusion: "success",
        runUrl: "https://github.com/BabylonJS/BabylonNative/actions/runs/1",
    },
});
assert.ok(boundedBody.includes("Additional reports were omitted"));
assert.ok(Buffer.byteLength(boundedBody, "utf8") <= MAX_COMMENT_BYTES);

const pull = {
    state: "open",
    head: { sha: headSha },
    base: {
        ref: "master",
        repo: { full_name: "BabylonJS/BabylonNative" },
    },
};
assert.ok(pullMatchesSource(pull, "BabylonJS/BabylonNative", "master", headSha));
assert.ok(!pullMatchesSource({ ...pull, state: "closed" }, "BabylonJS/BabylonNative", "master", headSha));
assert.ok(!pullMatchesSource({
    ...pull,
    base: { ...pull.base, ref: "release" },
}, "BabylonJS/BabylonNative", "master", headSha));

console.log("binary-size-comment tests passed");
