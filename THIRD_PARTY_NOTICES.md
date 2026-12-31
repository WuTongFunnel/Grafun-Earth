# Third-party data and dependencies

Grafun-Earth's original application and shader source code is licensed under MIT. This does not relicense external datasets, imagery, or vendored libraries. Their own licenses and credits continue to apply.

- **GeoNames** — global geographic names, downloaded 2027-01-01, CC BY 4.0: https://creativecommons.org/licenses/by/4.0/ . Source: https://www.geonames.org/export/ , https://download.geonames.org/export/dump/allCountries.zip . The application filters populated places, assigns display tiers, selects localized/ASCII labels and creates a binary geographic index (GFP2). Data is not a complete authoritative administrative register.
- **Natural Earth** — populated places (1:50m), public domain; https://www.naturalearthdata.com/about/terms-of-use/ . Chinese and English names were selected and serialized in TSV.
- **NASA Earth Observatory Black Marble (2016)** — NASA/NOAA Suomi NPP VIIRS night lights, used as a visual intensity mask rather than calibrated radiance. https://science.nasa.gov/earth/earth-observatory/earth-at-night/maps/ . Original grayscale imagery resampled into the Earth atlas alpha channel.
- **NASA Blue Marble (2002)** — satellite cloud mosaic, NASA Goddard Space Flight Center; Reto Stockli, enhancements by Robert Simmon. https://eoimages.gsfc.nasa.gov/images/imagerecords/57000/57747/cloud_combined_8192.tif . Historical cloud data, not a live forecast; no NASA endorsement. Web copies are resampled.
- **Grafun original project resources** — Earth base map RGB, Moon and Milky Way atlases, and atmospheric optical-depth/scattering LUTs originate from the author's Grafun project (https://github.com/WuTongFunnel/Grafun). The original project resource files are supplied for use with this renderer by its author; the MIT source-code grant does not assert a new license over underlying imagery from other sources. Individual original imagery provenance is not independently verified.
- **GLFW**, **GLM**, **Dear ImGui**, **volk**, **Vulkan-Headers** — upstream license texts are in `vendor/`. Redistribution preserves those notices. Build tools, drivers, and Node.js are not included in the application license.

Detailed bundled dataset attribution is in the asset directory's `*_sources.txt` and `Clouds_source.txt`. The aurora and atmosphere are rendering simulations and are not real-time weather or space-weather data.

