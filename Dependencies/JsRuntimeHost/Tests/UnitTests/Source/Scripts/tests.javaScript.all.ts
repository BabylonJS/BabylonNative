import "./tests.setup";
import "./tests.abortController";
import "./tests.xmlHttpRequest";
import "./tests.xmlHttpRequest.native";
import "./tests.xmlHttpRequest.wpt";
import "./tests.fetch";
import "./tests.fetch.native";
import "./tests.fetch.wpt";
import "./tests.scheduling";
import "./tests.webSocket";
import "./tests.url";
import "./tests.urlSearchParams";
import "./tests.console";
import "./tests.blob";
import "./tests.nodeApi";
import "./tests.performance";
import "./tests.textDecoder";
import "./tests.textEncoder";
import "./tests.file";
import "./tests.fileReader";
import "./tests.webAssembly";

declare const setExitCode: (code: number) => void;

function runTests() {
    mocha.run((failures: number) => {
        // Test program will wait for code to be set before exiting
        if (failures > 0) {
            // Failure
            setExitCode(1);
        } else {
            // Success
            setExitCode(0);
        }
    });
}

runTests();
