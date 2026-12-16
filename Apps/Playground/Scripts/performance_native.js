(function () {
    "use strict";

    var options = (typeof _playgroundOptions === "object" && _playgroundOptions) ? _playgroundOptions : {};
    var warmupFrames = options.performanceWarmupFrames || 0;
    var measuredFrames = options.performanceMeasuredFrames || 60;
    var repeatRuns = options.performanceRuns || 3;
    var reportName = options.performanceReport || "Performance/runtime-performance.json";
    var width = 600;
    var height = 400;
    var readinessTimeoutMs = 30000;
    var quantileSampleLimit = 4096;
    var initialBgfxStats = null;

    function finiteNumber(value) {
        return typeof value === "number" && isFinite(value);
    }

    function percentile(sorted, fraction) {
        return sorted[Math.max(0, Math.ceil(sorted.length * fraction) - 1)];
    }

    function median(sorted) {
        var middle = Math.floor(sorted.length / 2);
        return sorted.length % 2
            ? sorted[middle]
            : (sorted[middle - 1] + sorted[middle]) / 2;
    }

    function createAccumulator(seed) {
        return {
            sampleCount: 0,
            mean: 0,
            m2: 0,
            min: null,
            max: null,
            values: [],
            randomState: seed || 1
        };
    }

    function addValue(accumulator, value) {
        if (!finiteNumber(value)) {
            return;
        }

        accumulator.sampleCount++;
        var delta = value - accumulator.mean;
        accumulator.mean += delta / accumulator.sampleCount;
        accumulator.m2 += delta * (value - accumulator.mean);
        accumulator.min = accumulator.min === null ? value : Math.min(accumulator.min, value);
        accumulator.max = accumulator.max === null ? value : Math.max(accumulator.max, value);

        if (accumulator.values.length < quantileSampleLimit) {
            accumulator.values.push(value);
            return;
        }

        var state = accumulator.randomState;
        state ^= state << 13;
        state ^= state >>> 17;
        state ^= state << 5;
        accumulator.randomState = state >>> 0;
        var replacement = accumulator.randomState % accumulator.sampleCount;
        if (replacement < quantileSampleLimit) {
            accumulator.values[replacement] = value;
        }
    }

    function summarizeAccumulator(accumulator, runMedians) {
        if (accumulator.sampleCount === 0) {
            return null;
        }
        var sorted = accumulator.values.slice().sort(function (a, b) { return a - b; });
        var medians = (runMedians || []).filter(finiteNumber);
        var runMean = medians.length
            ? medians.reduce(function (total, value) { return total + value; }, 0) / medians.length
            : 0;
        var runVariance = medians.length
            ? medians.reduce(function (total, value) {
                var delta = value - runMean;
                return total + delta * delta;
            }, 0) / medians.length
            : 0;
        return {
            sampleCount: accumulator.sampleCount,
            quantileSampleCount: sorted.length,
            quantilesApproximate: accumulator.sampleCount > sorted.length,
            median: median(sorted),
            p90: percentile(sorted, 0.9),
            min: accumulator.min,
            max: accumulator.max,
            mean: accumulator.mean,
            stddev: Math.sqrt(accumulator.m2 / accumulator.sampleCount),
            runToRunCvPercent: runMean === 0 ? null : Math.sqrt(runVariance) * 100 / Math.abs(runMean),
            runMedians: medians
        };
    }

    var metricNames = [
        "cpuFrameMs",
        "cpuSubmitMs",
        "gpuFrameMs",
        "drawCalls",
        "computeCalls",
        "waitRenderMs",
        "waitSubmitMs",
        "textureMemoryBytes",
        "renderTargetMemoryBytes",
        "transientVertexBytes",
        "transientIndexBytes",
        "gpuMemoryUsedBytes"
    ];

    function createMetricAccumulators(seedBase) {
        var accumulators = {};
        metricNames.forEach(function (name, index) {
            accumulators[name] = createAccumulator((seedBase + (index + 1) * 2654435761) >>> 0);
        });
        return accumulators;
    }

    function addSample(accumulators, sample) {
        metricNames.forEach(function (name) {
            addValue(accumulators[name], sample[name]);
        });
    }

    function summarizeMetrics(accumulators, runs) {
        var metrics = {};
        metricNames.forEach(function (name) {
            var medians = (runs || []).map(function (run) {
                return run.metrics[name] ? run.metrics[name].median : null;
            });
            metrics[name] = summarizeAccumulator(accumulators[name], medians);
        });
        return metrics;
    }

    function milliseconds(value) {
        return finiteNumber(value) && value >= 0 ? value / 1000000 : null;
    }

    function safeNonNegativeInteger(value) {
        var number = typeof value === "string" ? Number(value) : value;
        return finiteNumber(number) && number >= 0 && number <= 9007199254740991 &&
            Math.floor(number) === number ? number : null;
    }

    function sampleFrameStats(engine, lastGpuFrameNum, firstMeasuredSubmissionFrameNum) {
        var stats = TestUtils.getBgfxStats();
        if (stats.ready === false) {
            return { ready: false };
        }
        if (!initialBgfxStats) {
            initialBgfxStats = stats;
        }
        var submittedFrameNum = safeNonNegativeInteger(stats.submittedFrameNum);
        var gpuFrameNum = safeNonNegativeInteger(stats.gpuFrameNum);
        var newGpuResult = gpuFrameNum !== null && gpuFrameNum !== lastGpuFrameNum;
        var hasGpuTiming = newGpuResult && finiteNumber(stats.gpuTimeNs) && stats.gpuTimeNs > 0;
        var gpuResultEligible = hasGpuTiming &&
            firstMeasuredSubmissionFrameNum !== null &&
            gpuFrameNum >= firstMeasuredSubmissionFrameNum;
        return {
            ready: true,
            submittedFrameNum: submittedFrameNum,
            gpuFrameNum: gpuFrameNum,
            gpuResultRejectedBeforeMeasurement: hasGpuTiming &&
                firstMeasuredSubmissionFrameNum !== null &&
                gpuFrameNum < firstMeasuredSubmissionFrameNum,
            renderWidth: safeNonNegativeInteger(engine.getRenderWidth()),
            renderHeight: safeNonNegativeInteger(engine.getRenderHeight()),
            metrics: {
                cpuFrameMs: milliseconds(stats.cpuTimeFrameNs),
                cpuSubmitMs: milliseconds(stats.cpuSubmitTimeNs),
                gpuFrameMs: gpuResultEligible ? stats.gpuTimeNs / 1000000 : null,
                drawCalls: safeNonNegativeInteger(stats.numDraw),
                computeCalls: safeNonNegativeInteger(stats.numCompute),
                waitRenderMs: milliseconds(stats.waitRenderNs),
                waitSubmitMs: milliseconds(stats.waitSubmitNs),
                textureMemoryBytes: safeNonNegativeInteger(stats.textureMemoryUsed),
                renderTargetMemoryBytes: safeNonNegativeInteger(stats.renderTargetMemoryUsed),
                transientVertexBytes: safeNonNegativeInteger(stats.transientVertexBufferUsed),
                transientIndexBytes: safeNonNegativeInteger(stats.transientIndexBufferUsed),
                gpuMemoryUsedBytes: safeNonNegativeInteger(stats.gpuMemoryUsed)
            }
        };
    }

    function createCamera(scene, position) {
        var camera = new BABYLON.FreeCamera("camera", position, scene);
        camera.setTarget(BABYLON.Vector3.Zero());
        camera.minZ = 0.1;
        camera.maxZ = 500;
        return camera;
    }

    function createPbrScene(engine) {
        var scene = new BABYLON.Scene(engine);
        createCamera(scene, new BABYLON.Vector3(0, 7, -18));
        new BABYLON.HemisphericLight("fill", new BABYLON.Vector3(0, 1, 0), scene).intensity = 0.55;
        var key = new BABYLON.PointLight("key", new BABYLON.Vector3(-6, 10, -8), scene);
        key.intensity = 0.8;
        var materials = [];
        for (var materialIndex = 0; materialIndex < 7; ++materialIndex) {
            var material = new BABYLON.PBRMaterial("pbr-" + materialIndex, scene);
            material.metallic = materialIndex / 6;
            material.roughness = 0.15 + materialIndex * 0.12;
            material.albedoColor = new BABYLON.Color3(
                0.25 + materialIndex * 0.08,
                0.65 - materialIndex * 0.06,
                0.35 + materialIndex * 0.04);
            materials.push(material);
        }
        for (var row = 0; row < 7; ++row) {
            for (var column = 0; column < 7; ++column) {
                var sphere = BABYLON.MeshBuilder.CreateSphere(
                    "pbr-sphere-" + row + "-" + column,
                    { diameter: 1.4, segments: 24 },
                    scene);
                sphere.position.set((column - 3) * 1.8, (row - 3) * 1.7, 0);
                sphere.material = materials[(row + column) % materials.length];
            }
        }
        return scene;
    }

    function createManyDrawCallsScene(engine) {
        var scene = new BABYLON.Scene(engine);
        createCamera(scene, new BABYLON.Vector3(0, 14, -32));
        new BABYLON.HemisphericLight("light", new BABYLON.Vector3(0.2, 1, -0.3), scene).intensity = 0.9;
        var material = new BABYLON.StandardMaterial("draw-material", scene);
        material.diffuseColor = new BABYLON.Color3(0.28, 0.55, 0.85);
        for (var row = 0; row < 16; ++row) {
            for (var column = 0; column < 20; ++column) {
                var box = BABYLON.MeshBuilder.CreateBox(
                    "draw-box-" + row + "-" + column,
                    { size: 0.85 },
                    scene);
                box.position.set((column - 9.5) * 1.15, (row - 7.5) * 1.15, (row % 3) * 0.25);
                box.rotation.y = (row + column) * 0.07;
                box.material = material;
            }
        }
        return scene;
    }

    function createShadowsPostProcessScene(engine) {
        var scene = new BABYLON.Scene(engine);
        var camera = createCamera(scene, new BABYLON.Vector3(0, 11, -24));
        var light = new BABYLON.DirectionalLight("shadow-light", new BABYLON.Vector3(-0.4, -1, 0.35), scene);
        light.position = new BABYLON.Vector3(12, 20, -12);
        light.intensity = 1.1;
        var shadow = new BABYLON.ShadowGenerator(1024, light);
        shadow.useBlurExponentialShadowMap = true;
        shadow.blurKernel = 16;
        var material = new BABYLON.StandardMaterial("shadow-material", scene);
        material.diffuseColor = new BABYLON.Color3(0.8, 0.35, 0.2);
        for (var index = 0; index < 48; ++index) {
            var mesh = index % 2 === 0
                ? BABYLON.MeshBuilder.CreateSphere("shadow-sphere-" + index, { diameter: 1.1, segments: 16 }, scene)
                : BABYLON.MeshBuilder.CreateBox("shadow-box-" + index, { size: 1.0 }, scene);
            mesh.position.set((index % 12 - 5.5) * 1.45, 0.7 + Math.floor(index / 12) * 1.4, (index % 3) * 0.8);
            mesh.material = material;
            shadow.addShadowCaster(mesh);
        }
        var ground = BABYLON.MeshBuilder.CreateGround("ground", { width: 30, height: 22 }, scene);
        ground.receiveShadows = true;
        var groundMaterial = new BABYLON.StandardMaterial("ground-material", scene);
        groundMaterial.diffuseColor = new BABYLON.Color3(0.45, 0.48, 0.52);
        ground.material = groundMaterial;
        new BABYLON.FxaaPostProcess("fxaa", 1.0, camera);
        return scene;
    }

    function createParticlesScene(engine) {
        var scene = new BABYLON.Scene(engine);
        createCamera(scene, new BABYLON.Vector3(0, 4, -14));
        new BABYLON.HemisphericLight("particle-light", new BABYLON.Vector3(0, 1, 0), scene);
        var texture = new BABYLON.RawTexture(
            new Uint8Array([255, 190, 64, 255]),
            1,
            1,
            BABYLON.Engine.TEXTUREFORMAT_RGBA,
            scene,
            false,
            false,
            BABYLON.Texture.NEAREST_SAMPLINGMODE,
            BABYLON.Engine.TEXTURETYPE_UNSIGNED_BYTE);
        var particles = new BABYLON.ParticleSystem("particles", 5000, scene);
        particles.particleTexture = texture;
        particles.emitter = BABYLON.Vector3.Zero();
        particles.minEmitBox = new BABYLON.Vector3(-1, -0.5, -1);
        particles.maxEmitBox = new BABYLON.Vector3(1, 0.5, 1);
        particles.color1 = new BABYLON.Color4(1, 0.65, 0.1, 1);
        particles.color2 = new BABYLON.Color4(0.9, 0.15, 0.02, 1);
        particles.colorDead = new BABYLON.Color4(0.1, 0.1, 0.1, 0);
        particles.minSize = 0.08;
        particles.maxSize = 0.35;
        particles.minLifeTime = 0.5;
        particles.maxLifeTime = 2.5;
        particles.emitRate = 2200;
        particles.blendMode = BABYLON.ParticleSystem.BLENDMODE_ADD;
        particles.direction1 = new BABYLON.Vector3(-2, 5, -2);
        particles.direction2 = new BABYLON.Vector3(2, 8, 2);
        particles.gravity = new BABYLON.Vector3(0, -2.5, 0);
        particles.start();
        return scene;
    }

    var scenes = [
        { name: "PBR material grid", category: "PBR materials", create: createPbrScene },
        { name: "Many independent meshes", category: "many draw calls", create: createManyDrawCallsScene },
        { name: "Shadow map and FXAA", category: "shadows and post-process", create: createShadowsPostProcessScene },
        { name: "CPU particle system", category: "particles", create: createParticlesScene }
    ];

    function runOnce(engine, definition, runIndex, sceneAccumulators) {
        return new Promise(function (resolve, reject) {
            var scene;
            var readyTimeoutObserver;
            var settled = false;

            function removeReadyTimeoutObserver() {
                if (readyTimeoutObserver) {
                    scene.onReadyTimeoutObservable.remove(readyTimeoutObserver);
                    readyTimeoutObserver = null;
                }
            }

            function fail(error) {
                if (settled) {
                    return;
                }
                settled = true;
                engine.stopRenderLoop();
                removeReadyTimeoutObserver();
                scene.dispose();
                reject(error);
            }

            try {
                scene = definition.create(engine);
                scene.useConstantAnimationDeltaTime = true;
                scene.onReadyTimeoutDuration = readinessTimeoutMs;
                readyTimeoutObserver = scene.onReadyTimeoutObservable.addOnce(function () {
                    fail(new Error("Timed out waiting " + readinessTimeoutMs + " ms for " +
                        definition.name + " to become ready."));
                });
            } catch (error) {
                reject(error);
                return;
            }

            scene.executeWhenReady(function () {
                if (settled) {
                    return;
                }
                removeReadyTimeoutObserver();

                var renderedFrames = 0;
                var submittedMeasuredFrames = 0;
                var measuredSamples = 0;
                var lastGpuFrameNum = null;
                var firstMeasuredSubmissionFrameNum = null;
                var rejectedPreMeasurementGpuResults = 0;
                var dimensions = null;
                var pendingFrames = [];
                var runAccumulators = createMetricAccumulators(runIndex + 1);
                engine.runRenderLoop(function () {
                    try {
                        var completedFrame = sampleFrameStats(
                            engine,
                            lastGpuFrameNum,
                            firstMeasuredSubmissionFrameNum);
                        if (!completedFrame.ready) {
                            scene.render();
                            return;
                        }
                        if (completedFrame.gpuFrameNum !== null) {
                            lastGpuFrameNum = completedFrame.gpuFrameNum;
                        }
                        if (completedFrame.gpuResultRejectedBeforeMeasurement) {
                            rejectedPreMeasurementGpuResults++;
                        }

                        // The after-render snapshot identifies the most recently submitted pending frame.
                        if (pendingFrames.length > 0) {
                            var latestPendingFrame = pendingFrames[pendingFrames.length - 1];
                            if (latestPendingFrame.submittedFrameNum === null) {
                                if (completedFrame.submittedFrameNum === null) {
                                    throw new Error("bgfx did not report the submitted frame number.");
                                }
                                latestPendingFrame.submittedFrameNum = completedFrame.submittedFrameNum;
                                latestPendingFrame.cpuFrameMs = completedFrame.metrics.cpuFrameMs;
                                if (latestPendingFrame.measured && firstMeasuredSubmissionFrameNum === null) {
                                    firstMeasuredSubmissionFrameNum = completedFrame.submittedFrameNum;
                                }
                            }
                        }

                        // bgfx exposes the completed half of its double-buffered frame state.
                        var pendingFrame = pendingFrames.length > 1 ? pendingFrames.shift() : null;
                        if (pendingFrame && pendingFrame.measured) {
                            if (!pendingFrame.renderWidth || !pendingFrame.renderHeight) {
                                throw new Error("The engine did not report valid render dimensions.");
                            }
                            if (!dimensions) {
                                dimensions = {
                                    width: pendingFrame.renderWidth,
                                    height: pendingFrame.renderHeight
                                };
                            } else if (dimensions.width !== pendingFrame.renderWidth ||
                                dimensions.height !== pendingFrame.renderHeight) {
                                throw new Error("Render dimensions changed during " + definition.name + ".");
                            }

                            var attributedMetrics = {};
                            metricNames.forEach(function (name) {
                                attributedMetrics[name] = completedFrame.metrics[name];
                            });
                            attributedMetrics.cpuFrameMs = pendingFrame.cpuFrameMs;
                            addSample(runAccumulators, attributedMetrics);
                            addSample(sceneAccumulators, attributedMetrics);
                            measuredSamples++;
                        }

                        if (measuredSamples >= measuredFrames) {
                            engine.stopRenderLoop();
                            setTimeout(function () {
                                if (settled) {
                                    return;
                                }
                                settled = true;
                                scene.dispose();
                                resolve({
                                    index: runIndex + 1,
                                    metrics: summarizeMetrics(runAccumulators, []),
                                    dimensions: dimensions,
                                    firstMeasuredSubmissionFrameNum: firstMeasuredSubmissionFrameNum,
                                    rejectedPreMeasurementGpuResults: rejectedPreMeasurementGpuResults
                                });
                            }, 0);
                            return;
                        }

                        scene.render();
                        var measured = renderedFrames >= warmupFrames &&
                            submittedMeasuredFrames < measuredFrames;
                        pendingFrames.push({
                            measured: measured,
                            submittedFrameNum: null,
                            cpuFrameMs: null,
                            renderWidth: safeNonNegativeInteger(engine.getRenderWidth()),
                            renderHeight: safeNonNegativeInteger(engine.getRenderHeight())
                        });
                        if (measured) {
                            submittedMeasuredFrames++;
                        }
                        renderedFrames++;
                    } catch (error) {
                        fail(error);
                    }
                });
            });
        });
    }

    function runScene(engine, definition) {
        var runs = [];
        var sequence = Promise.resolve();
        var sceneAccumulators = createMetricAccumulators(2166136261);
        var dimensions = null;
        for (var runIndex = 0; runIndex < repeatRuns; ++runIndex) {
            (function (index) {
                sequence = sequence.then(function () {
                    console.log("Performance: " + definition.name + " run " + (index + 1) + "/" + repeatRuns);
                    return runOnce(engine, definition, index, sceneAccumulators).then(function (run) {
                        if (!dimensions) {
                            dimensions = run.dimensions;
                        } else if (dimensions.width !== run.dimensions.width ||
                            dimensions.height !== run.dimensions.height) {
                            throw new Error("Render dimensions changed between runs of " + definition.name + ".");
                        }
                        runs.push(run);
                    });
                });
            })(runIndex);
        }
        return sequence.then(function () {
            var rejectedPreMeasurementGpuResults = runs.reduce(function (total, run) {
                return total + run.rejectedPreMeasurementGpuResults;
            }, 0);
            return {
                name: definition.name,
                category: definition.category,
                dimensions: dimensions,
                rejectedPreMeasurementGpuResults: rejectedPreMeasurementGpuResults,
                metrics: summarizeMetrics(sceneAccumulators, runs),
                runs: runs.map(function (run) {
                    return {
                        index: run.index,
                        firstMeasuredSubmissionFrameNum: run.firstMeasuredSubmissionFrameNum,
                        rejectedPreMeasurementGpuResults: run.rejectedPreMeasurementGpuResults,
                        metrics: run.metrics
                    };
                })
            };
        });
    }

    function hexadecimal(value) {
        var text = Number(value || 0).toString(16);
        while (text.length < 4) {
            text = "0" + text;
        }
        return "0x" + text;
    }

    function operatingSystem() {
        var platform = TestUtils.getPlatformName();
        return platform === "Unix" ? "Linux" : platform;
    }

    function resolveReportPath(path) {
        if (/^(?:[A-Za-z]:[\\/]|\/|\\\\)/.test(path)) {
            return path;
        }
        return TestUtils.getOutputDirectory() + "/" + path;
    }

    function formatMetric(metric) {
        return metric ? metric.median.toFixed(3) + " (CV " +
            (metric.runToRunCvPercent === null ? "n/a" : metric.runToRunCvPercent.toFixed(2) + "%") + ")" : "n/a";
    }

    try {
        if (!TestUtils.getBgfxStats || !TestUtils.writeTextFile) {
            throw new Error("Performance mode requires the bgfx TestUtils statistics API.");
        }
        var graphicsApi = TestUtils.getGraphicsApiName();
        if (graphicsApi === "WebGPU") {
            throw new Error("Performance mode requires a bgfx-backed graphics API.");
        }
        TestUtils.updateSize(width, height);
        TestUtils.setMSAASamples(0);
        var engine = new BABYLON.NativeEngine();
        engine.disableOfflineSupport = true;
        var results = [];
        var reportDimensions = null;
        var sequence = Promise.resolve();
        scenes.forEach(function (definition) {
            sequence = sequence.then(function () {
                return runScene(engine, definition).then(function (result) {
                    if (!reportDimensions) {
                        reportDimensions = result.dimensions;
                    } else if (reportDimensions.width !== result.dimensions.width ||
                        reportDimensions.height !== result.dimensions.height) {
                        throw new Error("Render dimensions changed between performance scenes.");
                    }
                    results.push(result);
                });
            });
        });
        sequence.then(function () {
            if (!initialBgfxStats) {
                throw new Error("bgfx statistics did not become ready.");
            }
            var report = {
                schemaVersion: 1,
                generatedAtUtc: new Date().toISOString(),
                revision: options.performanceRevision || "unknown",
                environment: {
                    os: operatingSystem(),
                    graphicsApi: graphicsApi,
                    jsEngine: TestUtils.getJavaScriptEngineName(),
                    configuration: options.performanceConfiguration || "unknown",
                    headless: true,
                    width: reportDimensions.width,
                    height: reportDimensions.height,
                    adapter: initialBgfxStats.renderer + " vendor=" + hexadecimal(initialBgfxStats.vendorId) +
                        " device=" + hexadecimal(initialBgfxStats.deviceId),
                    renderer: initialBgfxStats.renderer,
                    vendorId: initialBgfxStats.vendorId,
                    deviceId: initialBgfxStats.deviceId,
                    enumeratedGpus: initialBgfxStats.gpus,
                    gpuMemoryMaxBytes: safeNonNegativeInteger(initialBgfxStats.gpuMemoryMax)
                },
                settings: {
                    warmupFrames: warmupFrames,
                    measuredFrames: measuredFrames,
                    repeatRuns: repeatRuns,
                    sceneSource: "fixed synthetic scenes with no network assets"
                },
                notes: [
                    "Report-only: no performance threshold is evaluated.",
                    "bgfx GPU queries may complete several frames late; GPU results older than the first measured submission are rejected.",
                    "Hosted-runner software rasterizers and shared virtual machines are noisy; compare base and head on the same runner allocation."
                ],
                scenes: results
            };
            var reportPath = resolveReportPath(reportName);
            TestUtils.writeTextFile(reportPath, JSON.stringify(report, null, 2) + "\n");
            console.log("Performance report: " + reportPath);
            results.forEach(function (scene) {
                console.log("  " + scene.name + ": CPU " + formatMetric(scene.metrics.cpuFrameMs) +
                    " ms, GPU " + formatMetric(scene.metrics.gpuFrameMs) +
                    " ms, draws " + formatMetric(scene.metrics.drawCalls));
            });
            engine.dispose();
            TestUtils.exit(0);
        }).catch(function (error) {
            console.error("Performance run failed: " + (error.stack || error));
            engine.dispose();
            TestUtils.exit(1);
        });
    } catch (error) {
        console.error("Performance initialization failed: " + (error.stack || error));
        TestUtils.exit(1);
    }
})();
