# Third-party source notices

## Mesa GLU projection utilities

[glu.c](userspace/lib/libgl/glu.c) is derived from `src/libutil/project.c` in the [Mesa GLU 9.0.3 release](https://archive.mesa3d.org/glu/glu-9.0.3.tar.xz). The SHA-256 of the source archive is `bd43fe12f374b1192eb15fe20e45ff456b9bc26ab57f0eee919f96ca0f8a330f`.

The file retains the SGI Free Software License B 2.0 and copyright. KyroOS uses its native calling convention, headers and cosine implementation. GL matrices are converted to single precision when submitted to the native GL implementation. Only GLU projection utilities are included. Mesa Gallium, Zink and Lavapipe are separate porting targets.
