# Geo Slicer

Geo Slicer is [Bambu Studio](https://github.com/bambulab/BambuStudio) with a few extra tools:

- **Axis**, a page beside Quality, Strength, Speed and Support: curved layers, where X, Y and Z move together. A live picture shows the layers. Auto detect checks the model and curves the layers only where it helps and the nozzle stays clear.
- **Vase**, an icon in the toolbar: make a vase and put it on the plate.
- **No prime tower** on the A2L: after a color change the old color is flushed into the infill. What does not fit there is flushed out as waste.
- **Models**, a tab with the real websites MakerWorld, Printables and Thingiverse. "Open in slicer" and downloads can go straight to the plate.
- **Print with Bambu Studio** or **Bambu Connect**: the finished plate opens in Bambu Lab's own program, which has the login, the camera and the printer. Geo Slicer never pretends to be Bambu Studio.
- A folder that the Geo Slicer connector for Claude uses to steer the window. It cannot start a print.

Geo Slicer is a hobby project. It is not made or approved by Bambu Lab. The code is under AGPL-3.0 like Bambu Studio, see `LICENSE`. The changes are in the branch `geo`.

The Windows version is built under Actions, "Byg Geo Slicer".
