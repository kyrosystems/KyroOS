# Graphics and gears

Run `gears` from the console. Look for three rotating red, green and blue gears, a dark background and a timing display. Q or Esc returns to the shell. The 20-tooth gear drives two 10-tooth gears at twice its speed in the opposite direction. Motion follows timer ticks, so the rotation rate is independent of the frame counter.

[The demo](../userspace/gears/main.c) uses [native software GL](../userspace/lib/libgl/gl.c) and a [CPU rasterizer](../userspace/lib/libgl/rasterizer.c). It uses a subset of the fixed-function GL API. Upstream Mesa, hardware acceleration and OpenGL or Vulkan conformance are unverified or absent. The default ISO starts a text session.

If the screen stays blank, check the serial messages for framebuffer and depth allocation failures. Then [compare two captured frames](testing.md). The QEMU check also exits the program and checks the serial completion marker.
