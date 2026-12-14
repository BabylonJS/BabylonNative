import {
  Color3,
  FreeCamera,
  HemisphericLight,
  MeshBuilder,
  NativeEngine,
  RawTexture,
  Scene,
  StandardMaterial,
  Vector3,
} from "@babylonjs/core";

declare const captureActiveResourceStats: () => void;

const engine = new NativeEngine();

async function nextFrame(): Promise<void> {
  await new Promise<void>((resolve) => setTimeout(resolve, 1));
}

async function runRepeatedSceneLoadUnloadCycle(cycle: number): Promise<void> {
  const scene = new Scene(engine);
  let texture: RawTexture | undefined;

  try {
    const camera = new FreeCamera(`camera-${cycle}`, new Vector3(0, 1, -6), scene);
    camera.setTarget(Vector3.Zero());
    scene.activeCamera = camera;

    const light = new HemisphericLight(`light-${cycle}`, new Vector3(0, 1, 0), scene);
    light.intensity = 0.8;

    const pixels = new Uint8Array(64 * 64 * 4);
    for (let offset = 0; offset < pixels.length; offset += 4) {
      pixels[offset] = cycle % 2 === 0 ? 192 : 64;
      pixels[offset + 1] = 64;
      pixels[offset + 2] = cycle % 2 === 0 ? 64 : 192;
      pixels[offset + 3] = 255;
    }
    texture = RawTexture.CreateRGBATexture(pixels, 64, 64, scene, false, false);

    const box = MeshBuilder.CreateBox(`box-${cycle}`, { size: 1.5 }, scene);
    const boxMaterial = new StandardMaterial(`box-material-${cycle}`, scene);
    boxMaterial.diffuseTexture = texture;
    box.material = boxMaterial;

    const ground = MeshBuilder.CreateGround(`ground-${cycle}`, { width: 5, height: 5 }, scene);
    const groundMaterial = new StandardMaterial(`ground-material-${cycle}`, scene);
    groundMaterial.diffuseColor = new Color3(0.25, 0.5, 0.25);
    ground.material = groundMaterial;

    await scene.whenReadyAsync();
    for (let frame = 0; frame < 3; ++frame) {
      box.rotation.y += 0.2;
      scene.render();
      await nextFrame();
    }

    captureActiveResourceStats();
  } finally {
    texture?.dispose();
    scene.dispose();
  }
}

function disposeRepeatedSceneLoadUnloadEngine(): void {
  engine.dispose();
}

(globalThis as any).runRepeatedSceneLoadUnloadCycle = runRepeatedSceneLoadUnloadCycle;
(globalThis as any).disposeRepeatedSceneLoadUnloadEngine = disposeRepeatedSceneLoadUnloadEngine;
