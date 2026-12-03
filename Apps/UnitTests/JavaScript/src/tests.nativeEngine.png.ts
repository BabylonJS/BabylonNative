import * as Mocha from "mocha";
import { expect } from "chai";
import { Constants, NativeEngine, RawTexture, Scene, Texture } from "@babylonjs/core";

const fixtures: { name: string; png: string; pixels: number[]; width?: number; height?: number; tolerance?: number }[] = [
    {
        name: "16-bit RGBA",
        tolerance: 1,
        png: "iVBORw0KGgoAAAANSUhEUgAAAAQAAAABEAYAAACprNOOAAAAI0lEQVR4nGOo/38v9Ene//8MDP//NzBAeAwMIB4D4/9/90IBNYURsvcM43UAAAAASUVORK5CYII=",
        pixels: [128, 222, 227, 255, 0, 255, 128, 128, 222, 227, 0, 0, 255, 0, 255, 222],
    },
    {
        name: "16-bit RGB",
        tolerance: 1,
        png: "iVBORw0KGgoAAAANSUhEUgAAAAQAAAABEAIAAAAmzkTZAAAAG0lEQVR4nGOo/38v9EkeA8P//w0MMBYD4/9/AKWbDQOAUd17AAAAAElFTkSuQmCC",
        pixels: [128, 222, 227, 255, 0, 255, 128, 255, 222, 227, 0, 255, 255, 0, 255, 255],
    },
    {
        name: "16-bit grayscale",
        tolerance: 1,
        png: "iVBORw0KGgoAAAANSUhEUgAAAAQAAAABEAAAAACMx4xSAAAAEUlEQVR4nGOo/38v9Ene//8AGa4GAvbhooAAAAAASUVORK5CYII=",
        pixels: [128, 128, 128, 255, 222, 222, 222, 255, 227, 227, 227, 255, 255, 255, 255, 255],
    },
    {
        name: "16-bit grayscale with alpha",
        tolerance: 1,
        png: "iVBORw0KGgoAAAANSUhEUgAAAAQAAAABEAQAAAADpRsFAAAAF0lEQVR4nGOo/////73Q+v9P8hgYQCwAYP8KsdIXi8oAAAAASUVORK5CYII=",
        pixels: [128, 128, 128, 255, 222, 222, 222, 128, 227, 227, 227, 0, 255, 255, 255, 222],
    },
    {
        name: "8-bit RGB color key",
        png: "iVBORw0KGgoAAAANSUhEUgAAAAMAAAABCAIAAACUgoPjAAAABnRSTlMAAAAAAABupgeRAAAAD0lEQVR42mNgAAFGLhE5AAByAD7AYQaiAAAAAElFTkSuQmCC",
        width: 3,
        pixels: [0, 0, 0, 0, 0, 0, 1, 255, 10, 20, 30, 255],
    },
    {
        name: "8-bit grayscale color key",
        png: "iVBORw0KGgoAAAANSUhEUgAAAAMAAAABCAAAAAA+i0toAAAAAnRSTlMAf7YpoZUAAAAMSURBVHjaY2Co/w8AAgEBf4sbZGEAAAAASUVORK5CYII=",
        width: 3,
        pixels: [0, 0, 0, 255, 127, 127, 127, 0, 255, 255, 255, 255],
    },
    {
        name: "2-bit grayscale color key",
        png: "iVBORw0KGgoAAAANSUhEUgAAAAUAAAACAgAAAAD/sVEgAAAAAnRSTlMAApidrBQAAAAOSURBVHjaY5B2YJjcAAADMwFvhMae/wAAAABJRU5ErkJggg==",
        width: 5,
        height: 2,
        pixels: [
            0, 0, 0, 255, 85, 85, 85, 255, 170, 170, 170, 0, 255, 255, 255, 255, 85, 85, 85, 255,
            170, 170, 170, 0, 85, 85, 85, 255, 0, 0, 0, 255, 255, 255, 255, 255, 170, 170, 170, 0,
        ],
    },
    {
        name: "16-bit grayscale color key",
        png: "iVBORw0KGgoAAAANSUhEUgAAAAMAAAABEAAAAABuG5crAAAAAnRSTlMSNC/TSV4AAAAPSURBVHjaYxAyETJdfRYABIECBqQr4XkAAAAASUVORK5CYII=",
        width: 3,
        pixels: [18, 18, 18, 0, 18, 18, 18, 255, 171, 171, 171, 255],
    },
    {
        name: "16-bit RGB color key",
        png: "iVBORw0KGgoAAAANSUhEUgAAAAMAAAABEAIAAADEEl+gAAAABnRSTlMSNFZ4mryJ5E7mAAAAHElEQVR42mMQMgmrmLVHyDSsctbe1WdVMv7dAQBEhQi2aXh0TAAAAABJRU5ErkJggg==",
        width: 3,
        pixels: [18, 86, 154, 0, 18, 86, 154, 255, 171, 36, 254, 255],
    },
    {
        name: "8-bit opaque grayscale",
        png: "iVBORw0KGgoAAAANSUhEUgAAAAMAAAABCAAAAAA+i0toAAAADElEQVR42mNgqP8PAAIBAX+LG2RhAAAAAElFTkSuQmCC",
        width: 3,
        pixels: [0, 0, 0, 255, 127, 127, 127, 255, 255, 255, 255, 255],
    },
    {
        name: "8-bit grayscale with alpha",
        png: "iVBORw0KGgoAAAANSUhEUgAAAAMAAAABCAQAAACx6dw/AAAAD0lEQVR4nGNgYKh3+P8fAAXAAr4pW6ZDAAAAAElFTkSuQmCC",
        width: 3,
        pixels: [0, 0, 0, 0, 127, 127, 127, 64, 255, 255, 255, 255],
    },
];

function expectPixels(pixels: Uint8Array, fixture: typeof fixtures[number]): void {
    expect(pixels.length).to.equal(fixture.pixels.length);
    // WIC and bundled decoders quantize 16-bit channels to 8-bit with different rounding.
    for (let index = 0; index < pixels.length; ++index) {
        const expected = fixture.pixels[index];
        const tolerance = expected === 0 || expected === 255 ? 0 : fixture.tolerance ?? 0;
        expect(pixels[index], `channel ${index}`).to.be.closeTo(expected, tolerance);
    }
}

export function registerPngTests(
    describe: typeof Mocha.describe,
    it: typeof Mocha.it,
    enabled: boolean
): void {
    describe("NativeEngine PNG decoding", function () {
        this.timeout(10000);
        const test = enabled ? it : it.skip;
        for (const fixture of fixtures) {
            const width = fixture.width ?? 4;
            const height = fixture.height ?? 1;
            for (const generateMips of [false, true]) {
                test(`uploads ${fixture.name} PNG as browser RGBA8 (mips ${generateMips})`, async function () {
                    const engine = new NativeEngine();
                    const scene = new Scene(engine);
                    try {
                        const texture = await new Promise<Texture>((resolve, reject) => {
                            const image = new Texture(
                                "data:image/png;base64," + fixture.png, scene, !generateMips, false,
                                Constants.TEXTURE_NEAREST_SAMPLINGMODE, () => resolve(image),
                                message => reject(new Error(message || "PNG texture load failed"))
                            );
                        });
                        const pixels = await texture.readPixels();
                        if (!(pixels instanceof Uint8Array)) {
                            throw new Error("Expected unsigned-byte PNG texture readback");
                        }
                        expectPixels(pixels, fixture);
                        expect(texture.getSize().width).to.equal(width);
                        expect(texture.getSize().height).to.equal(height);
                        if (generateMips) {
                            const mipWidth = Math.max(1, width >> 1);
                            const mipHeight = Math.max(1, height >> 1);
                            // Read only the valid mip extent for odd-sized PNG fixtures.
                            const mip = await texture.readPixels(0, 1, null, true, false, 0, 0, mipWidth, mipHeight);
                            expect(mip instanceof Uint8Array).to.equal(true);
                            expect(mip?.byteLength).to.equal(mipWidth * mipHeight * 4);
                        }
                    } finally {
                        scene.dispose();
                        engine.dispose();
                    }
                });
            }
            test(`decodes ${fixture.name} PNG through Canvas images`, async function () {
                const engine = new NativeEngine();
                try {
                    const bitmap = await engine._createImageBitmapFromSource("data:image/png;base64," + fixture.png);
                    expect(bitmap.width).to.equal(width);
                    expect(bitmap.height).to.equal(height);
                    const pixels = engine.resizeImageBitmap(bitmap, width, height);
                    expectPixels(pixels, fixture);
                } finally {
                    engine.dispose();
                }
            });
        }

        // Uncompressed RGBA8 DDS with a full 4x4 -> 1x1 mip chain. Each texel's red channel encodes
        // its mip and row so the readback shows whether each level was flipped like level 0.
        function createMippedDds(): Uint8Array {
            const levels = [4, 2, 1];
            const header = new Uint32Array(32);
            header[0] = 0x20534444; // "DDS "
            header[1] = 124;
            header[2] = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000; // CAPS | HEIGHT | WIDTH | PIXELFORMAT | MIPMAPCOUNT
            header[3] = 4; // height
            header[4] = 4; // width
            header[7] = levels.length;
            header[19] = 32; // pixel format size
            header[20] = 0x1 | 0x40; // ALPHAPIXELS | RGB
            header[22] = 32;
            header[23] = 0x000000ff;
            header[24] = 0x0000ff00;
            header[25] = 0x00ff0000;
            header[26] = 0xff000000;
            header[27] = 0x1000 | 0x400000 | 0x8; // TEXTURE | MIPMAP | COMPLEX
            const texels: number[] = [];
            levels.forEach((size, mip) => {
                for (let y = 0; y < size; ++y) {
                    for (let x = 0; x < size; ++x) {
                        texels.push(mip * 64 + y * 16, x * 60, 0, 255);
                    }
                }
            });
            const dds = new Uint8Array(header.byteLength + texels.length);
            dds.set(new Uint8Array(header.buffer), 0);
            dds.set(texels, header.byteLength);
            return dds;
        }

        test("flips every level of a DDS mip chain consistently with invertY", async function () {
            const engine = new NativeEngine();
            const scene = new Scene(engine);
            try {
                // Returns the source row index read back at each destination row of the given mip.
                const loadRowOrders = async (invertY: boolean): Promise<number[][]> => {
                    const texture = await new Promise<Texture>((resolve, reject) => {
                        const image = new Texture(
                            "data:mipped-dds", scene, false, invertY, Constants.TEXTURE_NEAREST_SAMPLINGMODE, () => resolve(image),
                            (message, exception) => reject(exception ?? new Error(message || "DDS texture load failed")), createMippedDds().buffer
                        );
                    });
                    expect(texture.getSize().width).to.equal(4);
                    const orders: number[][] = [];
                    for (const [mip, size] of [[0, 4], [1, 2], [2, 1]]) {
                        const pixels = await texture.readPixels(0, mip, null, true, false, 0, 0, size, size);
                        if (!(pixels instanceof Uint8Array)) {
                            throw new Error("Expected RGBA8 DDS readback");
                        }
                        const rows: number[] = [];
                        for (let y = 0; y < size; ++y) {
                            const red = pixels[y * size * 4];
                            expect(red >> 6, `invertY ${invertY} mip ${mip} row ${y} level`).to.equal(mip);
                            rows.push((red >> 4) & 3);
                        }
                        orders.push(rows);
                    }
                    texture.dispose();
                    return orders;
                };

                const upright = [[0, 1, 2, 3], [0, 1], [0]];
                const flipped = [[3, 2, 1, 0], [1, 0], [0]];
                const plain = await loadRowOrders(false);
                const inverted = await loadRowOrders(true);
                // The readback origin is backend-specific; invertY must flip every level relative to the plain load.
                if (plain[0][0] === 0) {
                    expect(plain).to.deep.equal(upright);
                    expect(inverted).to.deep.equal(flipped);
                } else {
                    expect(plain).to.deep.equal(flipped);
                    expect(inverted).to.deep.equal(upright);
                }
            } finally {
                scene.dispose();
                engine.dispose();
            }
        });

        function createBc4sDds(): Uint8Array {
            const header = new Uint32Array(32);
            header[0] = 0x20534444; // "DDS "
            header[1] = 124;
            header[2] = 0x1 | 0x2 | 0x4 | 0x80000 | 0x1000; // CAPS | HEIGHT | WIDTH | LINEARSIZE | PIXELFORMAT
            header[3] = 8;
            header[4] = 4;
            header[5] = 16;
            header[19] = 32;
            header[20] = 0x4; // FOURCC
            header[21] = 0x53344342; // "BC4S"
            header[27] = 0x1000; // TEXTURE
            const blocks = new Uint8Array([
                0xc0, 0xc0, 0, 0, 0, 0, 0, 0, // -64 / 127
                0x40, 0x40, 0, 0, 0, 0, 0, 0, //  64 / 127
            ]);
            const dds = new Uint8Array(header.byteLength + blocks.byteLength);
            dds.set(new Uint8Array(header.buffer));
            dds.set(blocks, header.byteLength);
            return dds;
        }

        test("preserves negative BC4S samples while flipping", async function () {
            const engine = new NativeEngine();
            const scene = new Scene(engine);
            try {
                const loadPixels = async (invertY: boolean): Promise<Uint8Array | Float32Array> => {
                    const texture = await new Promise<Texture>((resolve, reject) => {
                        const image = new Texture(
                            "data:bc4s-dds", scene, true, invertY, Constants.TEXTURE_NEAREST_SAMPLINGMODE, () => resolve(image),
                            (message, exception) => reject(exception ?? new Error(message || "BC4S DDS texture load failed")), createBc4sDds().buffer
                        );
                    });
                    const pixels = await texture.readPixels();
                    texture.dispose();
                    if (!(pixels instanceof Uint8Array) && !(pixels instanceof Float32Array)) {
                        throw new Error("Expected BC4S DDS readback");
                    }
                    return pixels;
                };

                const readbacks = [await loadPixels(false), await loadPixels(true)];
                const flipped = readbacks.find((pixels): pixels is Float32Array => pixels instanceof Float32Array);
                if (!flipped) {
                    throw new Error("Expected the flipped signed BC4S DDS to use float readback");
                }
                const red = Array.from({ length: 8 }, (_, y) => flipped[y * 4 * 4]);
                expect(Math.min(...red)).to.be.lessThan(-0.49);
                expect(Math.max(...red)).to.be.greaterThan(0.49);
            } finally {
                scene.dispose();
                engine.dispose();
            }
        });

        function createPartialMippedDds(): Uint8Array {
            const levels = [
                { size: 8, color: [16, 32, 48, 255] },
                { size: 4, color: [80, 96, 112, 255] },
            ];
            const header = new Uint32Array(32);
            header[0] = 0x20534444; // "DDS "
            header[1] = 124;
            header[2] = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000; // CAPS | HEIGHT | WIDTH | PIXELFORMAT | MIPMAPCOUNT
            header[3] = 8;
            header[4] = 8;
            header[7] = levels.length;
            header[19] = 32;
            header[20] = 0x1 | 0x40; // ALPHAPIXELS | RGB
            header[22] = 32;
            header[23] = 0x000000ff;
            header[24] = 0x0000ff00;
            header[25] = 0x00ff0000;
            header[26] = 0xff000000;
            header[27] = 0x1000 | 0x400000 | 0x8; // TEXTURE | MIPMAP | COMPLEX
            const texels: number[] = [];
            for (const level of levels) {
                for (let texel = 0; texel < level.size * level.size; ++texel) {
                    texels.push(...level.color);
                }
            }
            const dds = new Uint8Array(header.byteLength + texels.length);
            dds.set(new Uint8Array(header.buffer));
            dds.set(texels, header.byteLength);
            return dds;
        }

        test("generates missing levels of a partial DDS mip chain", async function () {
            const engine = new NativeEngine();
            const scene = new Scene(engine);
            try {
                const texture = await new Promise<Texture>((resolve, reject) => {
                    const image = new Texture(
                        "data:partial-mipped-dds", scene, false, false, Constants.TEXTURE_NEAREST_SAMPLINGMODE, () => resolve(image),
                        (message, exception) => reject(exception ?? new Error(message || "Partial DDS texture load failed")), createPartialMippedDds().buffer
                    );
                });
                for (const [mip, size] of [[2, 2], [3, 1]]) {
                    const pixels = await texture.readPixels(0, mip, null, true, false, 0, 0, size, size);
                    if (!(pixels instanceof Uint8Array)) {
                        throw new Error("Expected RGBA8 partial DDS readback");
                    }
                    for (let texel = 0; texel < size * size; ++texel) {
                        expect(Array.from(pixels.subarray(texel * 4, texel * 4 + 4)), `mip ${mip} texel ${texel}`)
                            .to.deep.equal([80, 96, 112, 255]);
                    }
                }
                texture.dispose();
            } finally {
                scene.dispose();
                engine.dispose();
            }
        });
    });
}
