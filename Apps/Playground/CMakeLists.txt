FILE(GLOB REFERENCE_IMAGES RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "ReferenceImages/*")

set(BABYLON_SCRIPTS
    "../node_modules/@babylonjs/havok/lib/umd/HavokPhysics_umd.js"
    "../node_modules/@babylonjs/havok/lib/umd/HavokPhysics.wasm"
    "../node_modules/babylonjs-addons/babylonjs.addons.es5.js"
    "../node_modules/babylonjs-loaders/babylonjs.loaders.es5.js"
    "../node_modules/babylonjs/babylon.es5.js"
    "../node_modules/babylonjs-materials/babylonjs.materials.es5.js"
    "../node_modules/babylonjs-gui/babylon.gui.es5.js"
    "../node_modules/babylonjs-serializers/babylonjs.serializers.es5.js"
    "../node_modules/babylonjs-procedural-textures/babylonjs.proceduralTextures.es5.js"
    "../node_modules/earcut/dist/earcut.min.js")

set(DEPENDENCIES
    "../Dependencies/Arimo-Regular.ttf"
    "../Dependencies/Arimo-OFL.txt"
    "../Dependencies/Arimo-PROVENANCE.txt"
    "../Dependencies/DroidSans.ttf"
    "../Dependencies/DroidSans-APACHE-2.0.txt"
    "../Dependencies/DroidSans-PROVENANCE.txt"
    "../Dependencies/Tinos-Regular.ttf"
    "../Dependencies/Tinos-OFL.txt"
    "../Dependencies/Tinos-PROVENANCE.txt"
    "../Dependencies/ammo.js"
    "../Dependencies/meshwriter.min.js"
    "../Dependencies/recast.js")

set(SCRIPTS
    "Scripts/native_env.js"
    "Scripts/experience.js"
    "Scripts/playground_runner.js"
    "Scripts/performance_native.js"
    "Scripts/validation_native.js"
    "Scripts/dawn_playground.js"
    "Scripts/config.json")

if(BABYLON_NATIVE_PLAYGROUND_MOBILE_TESTS)
    list(APPEND SCRIPTS "Scripts/mobilePlaywright.js")
endif()

set(SOURCES
    "Shared/CommandLine.cpp"
    "Shared/CommandLine.h"
    "Shared/Diagnostics.cpp"
    "Shared/Diagnostics.h"
    "Shared/PlaygroundScripts.cpp"
    "Shared/PlaygroundScripts.h")

if(APPLE)
    find_library(JAVASCRIPTCORE_LIBRARY JavaScriptCore)
    if(IOS)
        set(PLAYGROUND_IOS_NETWORK_POLICY "")
        if(BABYLON_NATIVE_PLAYGROUND_MOBILE_TESTS)
            set(PLAYGROUND_IOS_NETWORK_POLICY [[
    <key>NSAppTransportSecurity</key>
    <dict>
        <key>NSExceptionDomains</key>
        <dict>
            <key>bs-local.com</key>
            <dict>
                <key>NSExceptionAllowsInsecureHTTPLoads</key>
                <true/>
                <key>NSIncludesSubdomains</key>
                <false/>
            </dict>
        </dict>
    </dict>]])
        endif()
        set(PLIST_FILE "${CMAKE_CURRENT_BINARY_DIR}/iOS/Info.plist")
        configure_file("${CMAKE_CURRENT_LIST_DIR}/iOS/Info.plist" "${PLIST_FILE}" @ONLY)
        set(STORYBOARD
            "${CMAKE_CURRENT_LIST_DIR}/iOS/Base.lproj/Main.storyboard"
            "${CMAKE_CURRENT_LIST_DIR}/iOS/Base.lproj/LaunchScreen.storyboard")
        set(RESOURCE_FILES ${STORYBOARD} ${SCRIPTS})
        # NativeXr is consumed transitively through `BabylonNativeEmbedding`
        # (the Apple interop static lib); no need to link it directly.
        set(ADDITIONAL_LIBRARIES PRIVATE z BabylonNativeEmbedding)
        set(SOURCES ${SOURCES}
            "iOS/AppDelegate.swift"
            "iOS/ViewController.swift"
            "iOS/Playground-Bridging-Header.h"
            "AppleShared/PlaygroundBootstrap.h"
            "AppleShared/PlaygroundBootstrap.mm"
            "AppleShared/GestureRecognizer.swift")
        set_source_files_properties(${SCRIPTS} ${BABYLON_SCRIPTS} ${DEPENDENCIES} PROPERTIES MACOSX_PACKAGE_LOCATION "Scripts")
        set_source_files_properties(${REFERENCE_IMAGES} PROPERTIES MACOSX_PACKAGE_LOCATION "ReferenceImages")
    elseif(VISIONOS)
        set(PLIST_FILE
            "${CMAKE_CURRENT_LIST_DIR}/visionOS/Info.plist")
        set(RESOURCE_FILES ${SCRIPTS})
        # NativeXr is consumed transitively through `BabylonNativeEmbedding`
        # (the Apple interop static lib); no need to link it directly.
        set(ADDITIONAL_LIBRARIES PRIVATE z BabylonNativeEmbedding)
        set(SOURCES ${SOURCES}
            "visionOS/App.swift"
            "visionOS/Playground-Bridging-Header.h"
            "AppleShared/PlaygroundBootstrap.h"
            "AppleShared/PlaygroundBootstrap.mm"
            "AppleShared/GestureRecognizer.swift")
        set_source_files_properties(${SCRIPTS} ${BABYLON_SCRIPTS} ${DEPENDENCIES} PROPERTIES MACOSX_PACKAGE_LOCATION "Scripts")
        set_source_files_properties(${REFERENCE_IMAGES} PROPERTIES MACOSX_PACKAGE_LOCATION "ReferenceImages")
    else()
        set(PLIST_FILE "${CMAKE_CURRENT_LIST_DIR}/macOS/Info.plist")
        set(STORYBOARD "${CMAKE_CURRENT_LIST_DIR}/macOS/Base.lproj/Main.storyboard")
        set(RESOURCE_FILES ${STORYBOARD})
        set(ADDITIONAL_LIBRARIES PRIVATE BabylonNativeEmbedding)
        set(SOURCES ${SOURCES}
            "macOS/main.mm"
            "macOS/AppDelegate.h"
            "macOS/AppDelegate.mm"
            "macOS/ViewController.h"
            "macOS/ViewController.mm"
            "AppleShared/PlaygroundBootstrap.h"
            "AppleShared/PlaygroundBootstrap.mm")
        set_source_files_properties(${SCRIPTS} ${BABYLON_SCRIPTS} ${DEPENDENCIES} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/Scripts")
        set_source_files_properties(${REFERENCE_IMAGES} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/ReferenceImages")
    endif()
    set(ADDITIONAL_LIBRARIES ${ADDITIONAL_LIBRARIES} PRIVATE ${JAVASCRIPTCORE_LIBRARY})
    set(RESOURCE_FILES ${STORYBOARD})

    # Remove -Wall and -Werror from the debug flags to make simulators work.
    string(REPLACE "-Wall" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    string(REPLACE "-Werror" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
elseif(UNIX)
    set(SOURCES ${SOURCES}
        "X11/App.cpp")
elseif(WINDOWS_STORE)
    set(APPX_FILES "UWP/Package.appxmanifest" "UWP/TemporaryKey.pfx")
    set_property(SOURCE ${APPX_FILES} PROPERTY VS_DEPLOYMENT_CONTENT 1)
    set(APPX_ASSETS
        "UWP/Assets/LockScreenLogo.scale-200.png"
        "UWP/Assets/SplashScreen.scale-200.png"
        "UWP/Assets/Square44x44Logo.scale-200.png"
        "UWP/Assets/Square44x44Logo.targetsize-24_altform-unplated.png"
        "UWP/Assets/Square150x150Logo.scale-200.png"
        "UWP/Assets/StoreLogo.png"
        "UWP/Assets/Wide310x150Logo.scale-200.png")
    set_property(SOURCE ${APPX_ASSETS} PROPERTY VS_DEPLOYMENT_CONTENT 1)
    set_property(SOURCE ${APPX_ASSETS} PROPERTY VS_DEPLOYMENT_LOCATION "Assets")
    set(SOURCES ${SOURCES}
        ${APPX_FILES}
        ${APPX_ASSETS}
        "UWP/App.cpp"
        "UWP/App.h")
elseif(WIN32)
    set(SOURCES ${SOURCES}
        "Win32/App.cpp"
        "Win32/App.h"
        "Win32/App.ico"
        "Win32/App.rc"
        "Win32/Resource.h"
        "Win32/small.ico"
        "Win32/targetver.h")
endif()

if(WIN32)
    if(WINDOWS_STORE)
        # UWP requires SUBSYSTEM:WINDOWS.
        set(WIN32_EXECUTABLE TRUE)
        add_executable(Playground WIN32 ${REFERENCE_IMAGES} ${BABYLON_SCRIPTS} ${DEPENDENCIES} ${SCRIPTS} ${SOURCES} ${RESOURCE_FILES})
    else()
        # Win32 desktop: SUBSYSTEM:CONSOLE so stdout/stderr behave like a
        # normal console app. /ENTRY:wWinMainCRTStartup keeps the existing
        # wWinMain entry point and all GUI code intact.
        add_executable(Playground ${REFERENCE_IMAGES} ${BABYLON_SCRIPTS} ${DEPENDENCIES} ${SCRIPTS} ${SOURCES} ${RESOURCE_FILES})
        set_target_properties(Playground PROPERTIES
            LINK_FLAGS "/SUBSYSTEM:CONSOLE /ENTRY:wWinMainCRTStartup")
    endif()
else()
    add_executable(Playground ${REFERENCE_IMAGES} ${BABYLON_SCRIPTS} ${DEPENDENCIES} ${SCRIPTS} ${SOURCES} ${RESOURCE_FILES})
endif()

warnings_as_errors(Playground)
if(BABYLON_NATIVE_PLAYGROUND_MOBILE_TESTS)
    target_compile_definitions(Playground PRIVATE BABYLON_NATIVE_PLAYGROUND_MOBILE_TESTS=1)
    if(IOS)
        set_target_properties(Playground PROPERTIES
            XCODE_ATTRIBUTE_SWIFT_ACTIVE_COMPILATION_CONDITIONS "MOBILE_VISUAL_TESTS")
    endif()
endif()
target_compile_definitions(Playground PRIVATE UNICODE)
target_compile_definitions(Playground PRIVATE _UNICODE)

if(WINDOWS_STORE)
    target_link_libraries(Playground PRIVATE windowsapp)
endif()

target_include_directories(Playground PRIVATE ".")

# The Embedding layer links and initializes the full canonical set of
# polyfills/plugins (Blob, Canvas, Console, File, GraphicsDevice, the
# Native* plugins — including NativeWebGPU when BABYLON_NATIVE_PLUGIN_NATIVEWEBGPU
# is ON — ScriptLoader, ShaderCache, the polyfills, etc.) and forwards them
# transitively, so the Playground only needs to list the libraries it consumes
# directly:
#   - Embedding : the Runtime + View API the host is built on.
#   - bx        : <bx/*.h> used by Shared/Diagnostics.cpp.
#   - TestUtils : <Babylon/Plugins/TestUtils.h> used by Win32/X11 --test mode.
target_link_libraries(Playground
    PRIVATE Embedding
    PRIVATE bx
    PRIVATE TestUtils
    ${ADDITIONAL_LIBRARIES}
    ${BABYLON_NATIVE_PLAYGROUND_EXTENSION_LIBRARIES})

# See https://gitlab.kitware.com/cmake/cmake/-/issues/23543
# If we can set minimum required to 3.26+, then we can use the `copy -t` syntax instead.
add_custom_command(TARGET Playground POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E $<IF:$<BOOL:$<TARGET_RUNTIME_DLLS:Playground>>,copy,true> $<TARGET_RUNTIME_DLLS:Playground> $<TARGET_FILE_DIR:Playground> COMMAND_EXPAND_LISTS)

if(BABYLON_NATIVE_PLUGIN_NATIVEWEBGPU AND WIN32 AND EXISTS "$ENV{SystemRoot}/System32/d3dcompiler_47.dll")
    # Dawn's D3D12 backend dynamically loads d3dcompiler_47.dll (FXC). The
    # Windows SDK ships a stub placeholder on PATH, so copy the real System32 DLL
    # beside the exe to guarantee RequestDevice succeeds.
    add_custom_command(TARGET Playground POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$ENV{SystemRoot}/System32/d3dcompiler_47.dll" "$<TARGET_FILE_DIR:Playground>"
        COMMENT "Copying d3dcompiler_47.dll for Dawn")
endif()

if(ANGLE_LIBEGL)
    add_custom_command(TARGET Playground POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ANGLE_LIBEGL}" "$<TARGET_FILE_DIR:Playground>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ANGLE_LIBGLESV2}" "$<TARGET_FILE_DIR:Playground>"
        COMMENT "Copying ANGLE libraries to Playground output directory"
    )
endif()

if (UNIX AND NOT APPLE AND NOT ANDROID AND GRAPHICS_API STREQUAL "OpenGL")
    # The X11 window takes the visual of bgfx's EGL config (X11/App.cpp).
    find_package(OpenGL REQUIRED COMPONENTS EGL)
    target_link_libraries(Playground PRIVATE OpenGL::EGL)
    target_compile_definitions(Playground PRIVATE PLAYGROUND_EGL_VISUAL)
endif()

if (UNIX AND NOT APPLE AND NOT ANDROID)
    # Ubuntu mixes old experimental header and new runtime libraries
    # Resulting in crash at runtime for std::filesystem
    # https://stackoverflow.com/questions/56738708/c-stdbad-alloc-on-stdfilesystempath-append
    target_link_libraries(Playground
        PRIVATE stdc++fs)
endif()

if(APPLE)
    if(IOS)
        set_target_properties(Playground PROPERTIES
            MACOSX_BUNDLE true
            MACOSX_BUNDLE_INFO_PLIST "${PLIST_FILE}"
            RESOURCE "${RESOURCE_FILES}"

            XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET ${DEPLOYMENT_TARGET}
            XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.BabylonNative.Playground.iOS"

            XCODE_ATTRIBUTE_SWIFT_VERSION "4.0"
            XCODE_ATTRIBUTE_SWIFT_OBJC_BRIDGING_HEADER "${CMAKE_CURRENT_LIST_DIR}/iOS/Playground-Bridging-Header.h"
            XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/Frameworks"
            XCODE_ATTRIBUTE_FRAMEWORK_SEARCH_PATHS "$(inherited) $(SDKROOT)$(SYSTEM_LIBRARY_DIR)/Frameworks"
            XCODE_ATTRIBUTE_ALWAYS_EMBED_SWIFT_STANDARD_LIBRARIES YES

            # CMake seems to add a custom flag "-Wno-unknown-pragmas" to the Swift compiler. That flag is used for Clang,
            # So we need to make sure we override it with nothing here in order to compile Swift.
            XCODE_ATTRIBUTE_OTHER_SWIFT_FLAGS "")

        # Swift support
        set(CMAKE_Swift_COMPILER_FORCED TRUE)
        set(CMAKE_Swift_LANGUAGE_VERSION 4.0)
        enable_language(Swift)
    elseif(VISIONOS)
        set_target_properties(Playground PROPERTIES
            MACOSX_BUNDLE true
            MACOSX_BUNDLE_INFO_PLIST "${PLIST_FILE}"
            RESOURCE "${RESOURCE_FILES}"

            XCODE_ATTRIBUTE_XROS_DEPLOYMENT_TARGET ${DEPLOYMENT_TARGET}
            XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.BabylonNative.Playground.visionOS"

            XCODE_ATTRIBUTE_SWIFT_VERSION "5.0"
            XCODE_ATTRIBUTE_SWIFT_OBJC_BRIDGING_HEADER "${CMAKE_CURRENT_LIST_DIR}/visionOS/Playground-Bridging-Header.h"
            XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/Frameworks"
            XCODE_ATTRIBUTE_FRAMEWORK_SEARCH_PATHS "$(inherited) $(SDKROOT)$(SYSTEM_LIBRARY_DIR)/Frameworks"
            XCODE_ATTRIBUTE_ALWAYS_EMBED_SWIFT_STANDARD_LIBRARIES YES
            XCODE_ATTRIBUTE_SWIFT_OBJC_INTEROP_MODE "objcxx"

            # CMake seems to add a custom flag "-Wno-unknown-pragmas" to the Swift compiler. That flag is used for Clang,
            # So we need to make sure we override it with nothing here in order to compile Swift.
            XCODE_ATTRIBUTE_OTHER_SWIFT_FLAGS "")

        # Swift support
        set(CMAKE_Swift_COMPILER_FORCED TRUE)
        set(CMAKE_Swift_LANGUAGE_VERSION 5.0)
        enable_language(Swift)
    else()
        target_link_libraries(Playground PUBLIC "-framework MetalKit")

        set_target_properties(Playground PROPERTIES
            MACOSX_BUNDLE true
            MACOSX_BUNDLE_INFO_PLIST "${PLIST_FILE}"
            RESOURCE "${RESOURCE_FILES}"
            FOLDER "Playground")
    endif()
    enable_objc_arc(Playground)
    set_property(TARGET Playground PROPERTY XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED YES)
endif()

if(WINDOWS_STORE)
    set_property(SOURCE ${SCRIPTS} ${BABYLON_SCRIPTS} ${DEPENDENCIES} PROPERTY VS_DEPLOYMENT_CONTENT 1)
    set_property(SOURCE ${SCRIPTS} ${BABYLON_SCRIPTS} ${DEPENDENCIES} PROPERTY VS_DEPLOYMENT_LOCATION "Scripts")
        set_property(SOURCE ${REFERENCE_IMAGES} PROPERTY VS_DEPLOYMENT_LOCATION "ReferenceImages")
else()
    foreach(SCRIPT ${SCRIPTS} ${BABYLON_SCRIPTS} ${DEPENDENCIES})
        get_filename_component(SCRIPT_NAME "${SCRIPT}" NAME)
        add_custom_command(
            OUTPUT "${CMAKE_CFG_INTDIR}/Scripts/${SCRIPT_NAME}"
            COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/${SCRIPT}" "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/Scripts/${SCRIPT_NAME}"
            COMMENT "Copying ${SCRIPT_NAME}"
            MAIN_DEPENDENCY "${CMAKE_CURRENT_SOURCE_DIR}/${SCRIPT}")
    endforeach()
    foreach(IMAGE ${REFERENCE_IMAGES})
        get_filename_component(IMAGE_NAME "${IMAGE}" NAME)
        add_custom_command(
            OUTPUT "${CMAKE_CFG_INTDIR}/ReferenceImages/${IMAGE_NAME}"
            COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/${IMAGE}" "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/ReferenceImages/${IMAGE_NAME}"
            COMMENT "Copying ${IMAGE_NAME}"
            MAIN_DEPENDENCY "${CMAKE_CURRENT_SOURCE_DIR}/${IMAGE}")
    endforeach()
endif()

set_property(TARGET Playground PROPERTY FOLDER Apps)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/../node_modules PREFIX Scripts FILES ${BABYLON_SCRIPTS})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/../Dependencies PREFIX Scripts FILES ${DEPENDENCIES})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${REFERENCE_IMAGES})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SCRIPTS})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES})
set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT Playground)
