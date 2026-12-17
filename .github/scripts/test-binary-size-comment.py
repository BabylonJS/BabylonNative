import argparse
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import textwrap
import zipfile


HEAD_SHA = "a" * 40
MARKER = "<!-- babylonnative-binary-size -->"


def extract_scripts(workflow):
    text = workflow.read_text(encoding="utf-8")
    blocks = re.findall(r"python3 .*? <<'PY'\n(.*?)\n\s+PY", text, re.DOTALL)
    if len(blocks) != 2:
        raise AssertionError(f"Expected two embedded Python scripts, found {len(blocks)}.")
    return [textwrap.dedent(block) for block in blocks]


def write_zip(path, data, mode=0, extra=False, contents=None):
    info = zipfile.ZipInfo("comment-data.json")
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = mode << 16
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr(info, json.dumps(data).encode() if contents is None else contents)
        if extra:
            archive.writestr("extra.json", b"{}")


def run(command, environment, succeeds):
    result = subprocess.run(command, env=environment, capture_output=True, text=True)
    if (result.returncode == 0) != succeeds:
        raise AssertionError(f"Unexpected exit {result.returncode}:\n{result.stdout}\n{result.stderr}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--work-dir", type=Path, required=True)
    options = parser.parse_args()
    root = options.work_dir.resolve()
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)

    workflow = Path(__file__).parents[1] / "workflows" / "binary-size-comment.yml"
    scripts = extract_scripts(workflow)
    script_paths = []
    for index, source in enumerate(scripts):
        compile(source, f"embedded-{index + 1}.py", "exec")
        path = root / f"embedded-{index + 1}.py"
        path.write_text(source, encoding="utf-8")
        script_paths.append(path)

    repository = {
        "id": 1,
        "full_name": "BabylonJS/BabylonNative",
        "default_branch": "master",
    }
    workflow_run = {
        "id": 10,
        "name": "Binary Size",
        "event": "pull_request",
        "head_sha": HEAD_SHA,
        "head_branch": "feature",
        "head_repository": {"id": 2},
        "repository": {"id": 1},
        "pull_requests": [],
    }
    pull = {
        "number": 123,
        "state": "open",
        "head": {"sha": HEAD_SHA, "ref": "feature", "repo": {"id": 2}},
        "base": {
            "ref": "master",
            "repo": {"id": 1, "full_name": "BabylonJS/BabylonNative"},
        },
    }
    event_path = root / "event.json"
    pulls_path = root / "pulls.json"
    artifact_path = root / "artifact.zip"
    comment_path = root / "comment.json"
    output_path = root / "output.txt"
    environment = os.environ | {"GITHUB_REPOSITORY": "BabylonJS/BabylonNative"}
    valid = {
        "version": 1,
        "pullRequest": 123,
        "headSha": HEAD_SHA,
        "reports": {"win32": {"base": 1000, "head": 1100}},
    }

    def validate(
        data=valid,
        *,
        event=workflow_run,
        pulls=(pull,),
        mode=0,
        extra=False,
        contents=None,
        succeeds=True,
    ):
        event_path.write_text(json.dumps({"repository": repository, "workflow_run": event}), encoding="utf-8")
        pulls_path.write_text(json.dumps([list(pulls)]), encoding="utf-8")
        write_zip(artifact_path, data, mode, extra, contents)
        comment_path.unlink(missing_ok=True)
        output_path.unlink(missing_ok=True)
        run(
            [
                sys.executable,
                script_paths[0],
                event_path,
                artifact_path,
                pulls_path,
                comment_path,
                output_path,
            ],
            environment,
            succeeds,
        )

    validate()
    body = json.loads(comment_path.read_text(encoding="utf-8"))["body"]
    assert body.startswith(MARKER)
    assert "Playground.exe" in body
    assert output_path.read_text(encoding="utf-8").startswith("pull_number=123\n")

    validate(mode=stat.S_IFIFO | 0o644, succeeds=False)
    validate(extra=True, succeeds=False)
    validate({**valid, "version": True}, succeeds=False)
    validate({**valid, "reports": {"unknown": {"base": 1, "head": 2}}}, succeeds=False)
    validate({**valid, "pullRequest": 124}, succeeds=False)
    validate(contents=json.dumps(valid).encode("utf-16"), succeeds=False)
    duplicate = json.dumps(valid).replace('"version": 1', '"version": 1, "version": 1', 1).encode()
    validate(contents=duplicate, succeeds=False)
    validate(pulls=({**pull, "head": {**pull["head"], "sha": "b" * 40}},), succeeds=False)
    validate(event={**workflow_run, "pull_requests": [{"number": 123, "head": {"sha": HEAD_SHA}}]})

    live_pull_path = root / "live-pull.json"
    comments_path = root / "comments.json"
    select_output = root / "select-output.txt"
    live_pull_path.write_text(json.dumps(pull), encoding="utf-8")
    comments_path.write_text(
        json.dumps(
            [[
                {"id": 50, "body": f"{MARKER}\nold", "user": {"login": "github-actions[bot]"}},
                {"id": 51, "body": f"{MARKER}\nspoof", "user": {"login": "someone"}},
            ]]
        ),
        encoding="utf-8",
    )
    select_environment = environment | {
        "EXPECTED_HEAD_SHA": HEAD_SHA,
        "EXPECTED_REPOSITORY_ID": "1",
        "EXPECTED_HEAD_REPOSITORY_ID": "2",
        "EXPECTED_BASE_BRANCH": "master",
    }
    run(
        [sys.executable, script_paths[1], live_pull_path, comments_path, select_output],
        select_environment,
        True,
    )
    assert select_output.read_text(encoding="utf-8") == "id=50\n"

    live_pull_path.write_text(
        json.dumps({**pull, "head": {**pull["head"], "sha": "b" * 40}}),
        encoding="utf-8",
    )
    run(
        [sys.executable, script_paths[1], live_pull_path, comments_path, select_output],
        select_environment,
        False,
    )
    print("binary-size comment tests passed")


if __name__ == "__main__":
    main()
