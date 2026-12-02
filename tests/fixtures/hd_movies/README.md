All images in these video fixtures come from FFmpeg's synthetic `testsrc2` generator, at 640×360 and 30 FPS for 0.8 seconds.

`av1.mp4` uses SVT-AV1 and 10-bit YUV420. `h264.mp4` uses H.264 with B-frames and 8-bit YUV420. Both record BT.709 limited-range video without audio. `reference-rgb.txt` contains sample RGB values from frames 0, 8 and 23, independently decoded using FFmpeg 7.0.1 with BT.709 limited-to-full conversion and bilinear chroma scaling.

`anamorphic.mp4` contains square-resolution video with a 2:1 sample aspect ratio. `rotated.mp4` contains the H.264 fixture with a 90-degree display transform. `vfr.mp4` is the H.264 fixture remuxed with one intermediate presentation timestamp shifted by 128 units of the 1/15360 time base, keeping all 24 frames and the original average frame rate of 30 FPS.

`half-tick.mp4` uses a 1/75 time base with canonical nearest-tick timestamps (0, 3, 5, 8, 10, and so on), so the odd frames round half up. Its 24 frames span exactly 60 ticks, preserving the 30 FPS average.
