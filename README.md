# Geo Slicer

Geo Slicer is [Bambu Studio](https://github.com/bambulab/BambuStudio) with a few extra tools:

- **Axis**, a page beside Quality, Strength, Speed and Support: curved layers, where X, Y and Z move together. Auto detect checks the model and curves the layers only where it helps and the nozzle stays clear.
- **Vase**, an icon in the toolbar: make a vase and put it on the plate.
- **No prime tower** on the A2L: after a color change the old color is flushed into the infill. What does not fit there is flushed out as waste.
- A folder that the Geo Slicer connector for Claude uses to steer the window. It cannot start a print.

Geo Slicer is a hobby project. It is not made or approved by Bambu Lab. The code is under AGPL-3.0 like Bambu Studio, see `LICENSE`. The changes are in the branch `geo`.

The Windows version is built under Actions, "Byg Geo Slicer".
