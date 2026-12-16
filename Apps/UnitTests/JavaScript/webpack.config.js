const path = require('path');
const webpack = require('webpack');

module.exports = {
  target: 'web',
  mode: 'development', // or 'production'
  devtool: false,
  entry: {
    "tests.javaScript.all": './src/tests.javaScript.all.ts',
    "tests.javaScript.repeatedSceneLoadUnload": './src/tests.javaScript.repeatedSceneLoadUnload.ts',
    "tests.externalTexture.render": './src/tests.externalTexture.render.ts',
    "tests.shaderCache.basicScene": './src/tests.shaderCache.basicScene.ts',
    "tests.shaderCompilation.comprehensiveGLSL": './src/tests.shaderCompilation.comprehensiveGLSL.ts',
    "tests.externalTexture.msaa": './src/tests.externalTexture.msaa.ts',
    "tests.externalTexture.deviceLoss": './src/tests.externalTexture.deviceLoss.ts',
    "tests.externalTexture.layerCount": './src/tests.externalTexture.layerCount.ts',
  },
  externals: {
    "@babylonjs/core": "BABYLON",
    "@babylonjs/materials": "BABYLON"
  },
  output: {
    filename: '[name].js',
    path: path.resolve(__dirname, 'dist'),
    chunkFormat: false,
  },
  plugins: [
    new webpack.ProvidePlugin({
      process: require.resolve('process/browser'),
      Buffer: ['buffer', 'Buffer'],
    }),
    new webpack.optimize.LimitChunkCountPlugin({
      maxChunks: 1, // ensures all code is in a single chunk
    }),
    new webpack.NormalModuleReplacementPlugin(
      /^node:(.+)$/,
      (resource) => {
        resource.request = resource.request.replace(/^node:/, '');
      }
    ),
  ],
  resolve: {
    extensions: ['.ts', '.js'],
    fallback: {
        'fs': false,
        'path': false,
        'util': false,
        'process': false,
        'buffer': false,
        stream: require.resolve('stream-browserify'),
        'events': false,
        'assert': false,
        'crypto': false,
        'url': false,
        'querystring': false,
        'http': false,
        'https': false,
        'zlib': false,
        'tty': false,
        'os': false,
        'child_process': false,
        'net': false,
        'dgram': false,
        'dns': false,
        'readline': false,
        'repl': false,
        'cluster': false,
        'vm': false,
        'domain': false,
        'constants': false,
        'module': false,
        'timers': false
    }
  },
  module: {
    rules: [
        {
          test: /\.(js|cjs|ts)$/,
          exclude: (modulePath) => {
            return (
              /node_modules/.test(modulePath) &&
              !/node_modules[\\/](?:@babylonjs|mocha|chai)/.test(modulePath)
            );
          },
          use: {
          loader: 'babel-loader',
          options: {
            compact: false,
            presets: [
              ['@babel/preset-env', {
                targets: {
                  ie: '11'
                }
              }]
            ],
            plugins: [
              path.resolve(__dirname, './babel-plugin-replace-bigint')
            ]
          }
        },
      }
      ],
  },
  watch: false, // enables file watcher
};
