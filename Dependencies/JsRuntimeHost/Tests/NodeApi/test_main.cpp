// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "test_main.h"

#include <gtest/gtest.h>
#include <gtest/internal/gtest-internal.h>

#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include "string_utils.h"

namespace fs = std::filesystem;

namespace node_api_tests {

namespace {

NodeApiTestConfig g_test_config{};
bool g_test_config_initialized = false;

const NodeApiTestConfig& RequireConfig() noexcept {
  if (!g_test_config_initialized) {
    std::cerr << "[NodeApiTests] configuration not initialized." << std::endl;
    std::abort();
  }
  return g_test_config;
}

std::string SanitizeName(const std::string& name) {
  return ReplaceAll(ReplaceAll(name, "-", "_"), ".", "_");
}

}  // namespace

std::unordered_set<std::string> ParseNativeSuites(const char* list) {
  std::unordered_set<std::string> suites;
  std::stringstream stream(list);
  std::string entry;
  while (std::getline(stream, entry, ',')) {
    if (!entry.empty()) {
      suites.insert(entry);
    }
  }
  return suites;
}

void InitializeNodeApiTests(const NodeApiTestConfig& config) noexcept {
  g_test_config = config;
  g_test_config_initialized = true;
}

const NodeApiTestConfig& GetNodeApiTestConfig() noexcept {
  return RequireConfig();
}

const NodeApiTestConfig& TestFixtureBase::Config() noexcept {
  return RequireConfig();
}

class NodeApiTestFixture : public TestFixtureBase {
 public:
  NodeApiTestFixture(fs::path jsFilePath, bool addonBuilt)
      : m_jsFilePath(std::move(jsFilePath)), m_addonBuilt(addonBuilt) {}

  void TestBody() override {
    const auto& config = Config();
    ASSERT_TRUE(static_cast<bool>(config.run_script))
        << "Node-API test runner is not configured.";

    // A script ending in '/' names an addon directory that is not built for the
    // engine, so every script that loads it is skipped.
    struct Exclusion {
      const char* script;
      bool applies;
      const char* reason;
      // nullptr only for limitations of the test runner rather than Node-API
      // defects.
      const char* issue;
    };
#if defined(JSR_NAPI_ENGINE_V8)
    constexpr bool kV8 = true;
#else
    constexpr bool kV8 = false;
#endif
#if defined(JSR_NAPI_ENGINE_HERMES)
    constexpr bool kHermes = true;
#else
    constexpr bool kHermes = false;
#endif
#if defined(JSR_NAPI_ENGINE_CHAKRA)
    constexpr bool kChakra = true;
#else
    constexpr bool kChakra = false;
#endif
#if defined(JSR_NAPI_ENGINE_QUICKJS)
    constexpr bool kQuickJS = true;
#else
    constexpr bool kQuickJS = false;
#endif
#if defined(JSR_NAPI_ENGINE_JAVASCRIPTCORE)
    constexpr bool kJavaScriptCore = true;
#else
    constexpr bool kJavaScriptCore = false;
#endif
#if defined(__ANDROID__)
    constexpr bool kAndroid = true;
#else
    constexpr bool kAndroid = false;
#endif
    // Each engine's known Node-API defects are tracked in one issue.
#if defined(JSR_NAPI_ENGINE_V8)
    static constexpr const char* kEngineIssue =
        "https://github.com/BabylonJS/BabylonNative/issues/2125";
#elif defined(JSR_NAPI_ENGINE_HERMES)
    static constexpr const char* kEngineIssue =
        "https://github.com/BabylonJS/BabylonNative/issues/2126";
#elif defined(JSR_NAPI_ENGINE_CHAKRA)
    static constexpr const char* kEngineIssue =
        "https://github.com/BabylonJS/BabylonNative/issues/2127";
#elif defined(JSR_NAPI_ENGINE_QUICKJS)
    static constexpr const char* kEngineIssue =
        "https://github.com/BabylonJS/BabylonNative/issues/2128";
#elif defined(JSR_NAPI_ENGINE_JAVASCRIPTCORE)
    static constexpr const char* kEngineIssue =
        "https://github.com/BabylonJS/BabylonNative/issues/2129";
#else
#error "Unknown Node-API engine"
#endif
    static constexpr const char* kNoSpawnSync =
        "the in-process Android runner cannot spawn the child process this "
        "test runs";
    static constexpr const char* kDefineClassNullProperties =
        "napi_define_class dereferences a NULL properties array (crash)";
    static constexpr const char* kInt64Overflow =
        "napi_get_value_int64 casts out-of-range doubles instead of saturating";
    static constexpr const char* kHermesWrapFinalizer =
        "Hermes runs a napi_wrap finalizer only at env shutdown, not on "
        "garbage collection, when a result reference is requested";
    static constexpr Exclusion kExclusions[] = {
        {"test_date/",
         kChakra || kJavaScriptCore,
         "the engine has no napi_create_date, napi_is_date or "
         "napi_get_date_value",
         kEngineIssue},
        {"test_general/",
         kQuickJS,
         "QuickJS has no napi_adjust_external_memory",
         kEngineIssue},
        {"test_general/test.js",
         kV8,
         "V8 napi_get_version reports 9 instead of the shared header's 7",
         kEngineIssue},
        {"test_general/testNapiRun.js",
         kV8,
         "V8 napi_run_script aborts on a non-string script instead of "
         "returning "
         "napi_string_expected",
         kEngineIssue},
        {"test_general/testNapiRun.js",
         kHermes,
         "Hermes exports the 3-argument napi_run_script, but the shared header "
         "declares the 4-argument variant",
         kEngineIssue},
        {"7_factory_wrap/test.js", kHermes, kHermesWrapFinalizer, kEngineIssue},
        {"8_passing_wrapped/test.js",
         kHermes,
         kHermesWrapFinalizer,
         kEngineIssue},
        {"test_constructor/test.js",
         kHermes,
         "read-only and getter-only assignment errors use non-V8 message text",
         kEngineIssue},
        {"test_constructor/test.js",
         kChakra || kQuickJS,
         "napi_define_class dereferences a NULL properties array (crash); "
         "read-only assignment errors also use non-V8 message text",
         kEngineIssue},
        {"test_constructor/test_null.js",
         kChakra || kQuickJS || kJavaScriptCore,
         kDefineClassNullProperties,
         kEngineIssue},
        {"test_number/test.js",
         kChakra || kQuickJS,
         kInt64Overflow,
         kEngineIssue},
        {"test_bigint/test.js",
         kChakra,
         "Chakra has no BigInt, so the script's BigInt literals do not parse",
         kEngineIssue},
        {"test_typedarray/test.js",
         kChakra,
         "Chakra cannot detach an ArrayBuffer, so napi_detach_arraybuffer "
         "throws ENOTSUP",
         kEngineIssue},
        {"test_conversions/test.js",
         kChakra,
         "Chakra does not clear the last error on success, and string getters "
         "check the length pointer before the value type",
         kEngineIssue},
        {"test_dataview/test.js",
         kChakra,
         "Chakra napi_get_dataview_info only accepts DataViews created by "
         "napi_create_dataview",
         kEngineIssue},
        {"test_function/test.js",
         kChakra,
         "Chakra napi_create_function accepts a NULL callback, and returning "
         "from a callback with an exception pending crashes",
         kEngineIssue},
        {"test_general/testFinalizer.js",
         kChakra,
         "Chakra napi_add_finalizer is not implemented",
         kEngineIssue},
        {"test_instance_data/test.js",
         kChakra,
         "Chakra napi_add_finalizer is not implemented",
         kEngineIssue},
        {"test_general/testInstanceOf.js",
         kChakra,
         "Chakra napi_instanceof ignores Symbol.hasInstance",
         kEngineIssue},
        {"test_general/testNapiRun.js",
         kChakra,
         "Chakra napi_run_script returns napi_invalid_arg instead of "
         "napi_string_expected for a non-string script",
         kEngineIssue},
        {"test_conversions/test.js",
         kQuickJS,
         "QuickJS number getters coerce non-numbers instead of returning "
         "napi_number_expected, and string getters accept NULL buf and result",
         kEngineIssue},
        {"test_new_target/test.js",
         kQuickJS || kJavaScriptCore,
         "napi_create_function returns a function that is not a constructor, "
         "so a class cannot extend it",
         kEngineIssue},
        {"test_array/test.js",
         kHermes || kJavaScriptCore,
         "napi_create_array_with_length throws a RangeError for the maximum "
         "array length (2^32-1) instead of returning an array",
         kEngineIssue},
        {"test_constructor/test.js",
         kJavaScriptCore,
         "napi_define_class dereferences a NULL properties array (crash); "
         "napi_define_properties takes enumerable from napi_configurable, and "
         "read-only assignment errors use non-V8 message text",
         kEngineIssue},
        {"test_constructor/test2.js",
         kJavaScriptCore,
         "JavaScriptCore napi_define_class does not set the constructor's name",
         kEngineIssue},
        {"test_conversions/test.js",
         kJavaScriptCore,
         "JavaScriptCore value getters coerce instead of returning "
         "napi_*_expected, and string getters write through a NULL result "
         "when buf is NULL (crash)",
         kEngineIssue},
        {"test_exception/testFinalizerException.js",
         kJavaScriptCore,
         "JavaScriptCore runs the external's finalizer only at context "
         "teardown, where napi_throw_error allocates during garbage "
         "collection and aborts",
         kEngineIssue},
        {"test_function/test.js",
         kJavaScriptCore,
         "JavaScriptCore napi_create_function ignores the name length and "
         "accepts a NULL callback",
         kEngineIssue},
        {"test_general/testFinalizer.js",
         kJavaScriptCore,
         "JavaScriptCore does not call napi_add_finalizer callbacks before "
         "exit (0 of 2 expected calls)",
         kEngineIssue},
        {"test_instance_data/test.js",
         kJavaScriptCore,
         "JavaScriptCore does not call napi_add_finalizer callbacks on garbage "
         "collection (0 of 1 expected calls)",
         kEngineIssue},
        {"test_general/testNapiRun.js",
         kJavaScriptCore,
         "JavaScriptCore napi_run_script converts a non-string script to a "
         "string instead of returning napi_string_expected",
         kEngineIssue},
        {"test_general/testNapiStatus.js",
         kJavaScriptCore,
         "JavaScriptCore napi_get_value_double coerces a string instead of "
         "returning napi_number_expected",
         kEngineIssue},
        {"test_general/testV8Instanceof.js",
         kJavaScriptCore,
         "JavaScriptCore napi_instanceof passes a non-object constructor to "
         "JSValueIsInstanceOfConstructor (crash)",
         kEngineIssue},
        {"test_number/test.js",
         kJavaScriptCore,
         "JavaScriptCore integer getters cast out-of-range doubles instead of "
         "wrapping (int32/uint32) or saturating (int64)",
         kEngineIssue},
        {"test_reference_double_free/test_wrap.js",
         kJavaScriptCore,
         "JavaScriptCore napi_remove_wrap rejects an object wrapped with a "
         "NULL native pointer",
         kEngineIssue},
        {"test_typedarray/test.js",
         kAndroid && kJavaScriptCore,
         "jsc-android has no ArrayBuffer.prototype.transfer, so "
         "napi_detach_arraybuffer throws ENOTSUP",
         kEngineIssue},
        {"test_exception/testFinalizerException.js",
         kAndroid,
         kNoSpawnSync,
         nullptr},
        {"test_general/testEnvCleanup.js", kAndroid, kNoSpawnSync, nullptr},
    };
    const std::string path = m_jsFilePath.generic_string();
    for (const Exclusion& exclusion : kExclusions) {
      if (exclusion.applies &&
          path.find(exclusion.script) != std::string::npos) {
        if (exclusion.issue != nullptr) {
          GTEST_SKIP() << exclusion.reason << " (" << exclusion.issue << ")";
        }
        GTEST_SKIP() << exclusion.reason;
      }
    }
    ASSERT_TRUE(m_addonBuilt) << "the addon is not built for this engine and "
                                 "no exclusion gives a reason";

    ProcessResult result = config.run_script(m_jsFilePath);
    if (result.status == 0) {
      return;
    }

    if (!result.std_error.empty()) {
      std::stringstream errorStream(result.std_error);
      std::vector<std::string> errorLines;
      std::string line;
      while (std::getline(errorStream, line)) {
        if (!line.empty() && line.back() == '\r') {
          line.pop_back();
        }
        errorLines.push_back(line);
      }
      if (errorLines.size() >= 3) {
        std::string file = errorLines[0].rfind("file:", 0) == 0
                               ? errorLines[0].substr(5)
                               : "<Unknown>";
        int lineNumber = errorLines[1].rfind("line:", 0) == 0
                             ? std::stoi(errorLines[1].substr(5))
                             : 0;
        std::string message = errorLines[2];
        std::stringstream details;
        for (size_t i = 3; i < errorLines.size(); ++i) {
          details << errorLines[i] << std::endl;
        }
        GTEST_MESSAGE_AT_(file.c_str(),
                          lineNumber,
                          message.c_str(),
                          ::testing::TestPartResult::kFatalFailure)
            << details.str();
        return;
      }
    }

    ADD_FAILURE() << "node_lite exited with status " << result.status
                  << "\nstdout:\n"
                  << result.std_output << "\nstderr:\n"
                  << result.std_error;
  }

  static void Register() {
    const auto& config = Config();
    const fs::path& js_root = config.js_root;
    if (js_root.empty()) {
      std::cerr << "[NodeApiTests] JS root directory not configured."
                << std::endl;
      std::abort();
    }

    for (const fs::directory_entry& dir_entry :
         fs::recursive_directory_iterator(js_root)) {
      if (!dir_entry.is_regular_file() ||
          dir_entry.path().extension() != ".js") {
        continue;
      }

      fs::path jsFilePath = dir_entry.path();
      fs::path suitePath = jsFilePath.parent_path().parent_path();
      std::string suiteFolder = suitePath.filename().string();

      std::string moduleName = jsFilePath.parent_path().filename().string();
      bool addonBuilt = config.enabled_native_suites.count(moduleName) > 0;
      if (suiteFolder == "basics") {
        addonBuilt = true;
      } else if (suiteFolder == "js-native-api") {
        // A listed addon that is not built still registers, so its exclusion
        // must give a reason.
        if (config.all_native_suites.count(moduleName) == 0) {
          continue;
        }
      } else if (suiteFolder == "bn-regressions") {
        if (!addonBuilt) {
          continue;
        }
      } else {
        continue;
      }

      std::string testSuiteName = SanitizeName(suiteFolder);
      std::string testName =
          SanitizeName(jsFilePath.parent_path().filename().string() + "_" +
                       jsFilePath.filename().string());

      ::testing::RegisterTest(testSuiteName.c_str(),
                              testName.c_str(),
                              nullptr,
                              nullptr,
                              jsFilePath.string().c_str(),
                              1,
                              [jsFilePath, addonBuilt]() {
                                return new NodeApiTestFixture(jsFilePath,
                                                              addonBuilt);
                              });
    }
  }

 private:
  fs::path m_jsFilePath;
  bool m_addonBuilt;
};

void RegisterNodeApiTests() {
  NodeApiTestFixture::Register();
}

}  // namespace node_api_tests
