# Map configuration

The default grid is built into the application. It gives a geographical reference for a trajectory and works without internet access. 3D uses the WGS84 ellipsoid as its reference surface until you load terrain.

## Local street and satellite imagery

In **Settings → Local map layers**, choose a folder for **Street imagery** or **Satellite imagery**. It must expose Web Mercator XYZ PNG tiles:

```text
chosen-folder/
  10/511/341.png
  11/1023/683.png
```

The directory uses top-origin XYZ row numbers. Convert TMS bottom-origin trees, MBTiles or JPEG-only sets to XYZ PNG before selection. Tile zooms range from 0 through 22. A regional archive can leave gaps outside its bounds. Where a tile is unavailable, the geographic grid remains visible. Enter the attribution required by your map provider in the corresponding settings field. Choose the configured layer using the map toolbar.

## Local terrain

Choose a Cesium-compatible **quantized-mesh** directory containing `layer.json` and the local tile paths it references. This version accepts `z/x/y.terrain`, including gzip-encoded tile files. Use relative in-directory references, with the scheme and projection recorded in `layer.json`. Terrain heights should be WGS84 ellipsoid heights for alignment with the 3D track. Enable the layer under **Layers → Local terrain**. Terrain imagery and terrain height are independent.

Only use tile sets you have permission to store and display. The app does not download offline map packs.

## Optional online street layer

Enable **Online street imagery** in settings, then deliberately select **OpenStreetMap** in the map toolbar. Your IP address and requested tile coordinates are visible to the provider, which can indicate the area you are viewing. Disable the setting to stop future online map requests and return to the grid or local tiles. See the [tile usage policy](https://operations.osmfoundation.org/policies/tiles/) and [copyright and attribution](https://www.openstreetmap.org/copyright). The layer supports interactive viewing and uses the provider's cache policy. It has no bulk download feature.
