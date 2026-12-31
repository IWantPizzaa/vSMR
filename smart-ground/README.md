# Smart Ground

Experimental ground routing and alert module for LFPG, with native data for LFLL.

Build with `npm run build` and run tests with `npm test` from this directory.

## LFLL

`scripts/import_lfll.py` builds the four `vSMR/data/SmartGround/lfll*.json` files from the bundled AVISO map and the pinned Ramp Agent stands. `--check` compares them with the committed files and `--refresh` downloads the stands again. Taxiway directions, wingspan limits, holding points and pushback lanes are constants at the top of the script.

The native engine reads the files directly: the TypeScript lab only knows LFPG. A new airport needs its four files, an entry in `vSMR/src/smart_ground/SmartGroundAirports.hpp`, its default holding points in `vSMR/data/holding_points.json` and its file names in the two update allow-lists.
