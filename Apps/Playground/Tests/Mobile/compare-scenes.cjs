const fs = require("node:fs");

function collectTitles(report) {
    if (!Array.isArray(report.suites)) {
        throw new Error("Playwright JSON report does not contain suites");
    }
    const titles = [];
    function visit(suites) {
        for (const suite of suites) {
            for (const spec of suite.specs || []) {
                if (typeof spec.title !== "string" || !spec.title) {
                    throw new Error("Playwright JSON report contains a scene without a title");
                }
                titles.push(spec.title);
            }
            visit(suite.suites || []);
        }
    }
    visit(report.suites);
    if (new Set(titles).size !== titles.length) {
        throw new Error("Playwright JSON report contains duplicate scene titles");
    }
    return titles.sort();
}

function compareTitles(previous, current) {
    const oldTitles = collectTitles(previous);
    const newTitles = collectTitles(current);
    const newSet = new Set(newTitles);
    const oldSet = new Set(oldTitles);
    return {
        added: newTitles.filter(title => !oldSet.has(title)),
        removed: oldTitles.filter(title => !newSet.has(title))
    };
}

function main([previousPath, currentPath, previousRepository, previousRef, currentRepository, currentRef]) {
    if (!previousPath || !currentPath || !previousRepository || !previousRef || !currentRepository || !currentRef) {
        throw new Error("Usage: node compare-scenes.cjs <previous.json> <current.json> <previous-repo> <previous-sha> <current-repo> <current-sha>");
    }
    const changes = compareTitles(
        JSON.parse(fs.readFileSync(previousPath, "utf8")),
        JSON.parse(fs.readFileSync(currentPath, "utf8"))
    );
    const lines = [
        "## Native scene selection change",
        "",
        `Babylon.js: \`${previousRepository}@${previousRef}\` → \`${currentRepository}@${currentRef}\``,
        "",
        changes.added.length ? `**Added (${changes.added.length}):** ${changes.added.map(title => `\`${title}\``).join(", ")}` : "**Added:** none",
        changes.removed.length ? `**Removed (${changes.removed.length}):** ${changes.removed.map(title => `\`${title}\``).join(", ")}` : "**Removed:** none",
        ""
    ];
    console.log(lines.join("\n"));
    if (process.env.GITHUB_STEP_SUMMARY) {
        fs.appendFileSync(process.env.GITHUB_STEP_SUMMARY, lines.join("\n"));
    }
}

if (require.main === module) {
    try {
        main(process.argv.slice(2));
    } catch (error) {
        console.error(error.message);
        process.exitCode = 1;
    }
}

module.exports = { collectTitles, compareTitles };
