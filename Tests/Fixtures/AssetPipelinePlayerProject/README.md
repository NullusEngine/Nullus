# Asset pipeline Player acceptance project

This fixture uses the 2D template scene and Sprite source so the Player build
must cook a scene, a texture, and a Sprite sub-asset. Its Shipping profile has
no loose raw asset extensions; the published Player should run from its
manifest and Artifact packages without the project's source `Assets` tree.

Run `NullusBuild` against a temporary copy of this directory. The build writes
its ArtifactDB and intermediate cook data under the project `Library` folder.
