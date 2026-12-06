import { defineConfig } from 'vite';
import { viteStaticCopy } from 'vite-plugin-static-copy';

export default defineConfig({
  define: { CESIUM_BASE_URL: JSON.stringify('/cesium/') },
  plugins: [viteStaticCopy({
    targets: ['Assets', 'ThirdParty', 'Workers', 'Widgets'].map(dir => ({
      src: `node_modules/cesium/Build/Cesium/${dir}`, dest: 'cesium',
    })),
  })],
  build: { chunkSizeWarningLimit: 5500 },
});
