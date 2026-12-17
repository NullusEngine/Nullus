# Frame Debugger

Open **Window > Analysis > Frame Debugger** to inspect local editor rendering. With a rendering driver, one capture covers a submitted render package. It can contain multiple graphics and compute command buffers. Events follow batch submission order, with child commands inserted at their execution point in the parent. Other views and platform windows submitted independently have separate boundaries.

## Capture and navigate

1. Keep the relevant view rendering. Select **Capture** for the next completed recording or **Enable** for continuous updates. A recording reset before completion leaves the capture armed.
2. Select **Disable** to keep the current result and stop updates. Closing the panel also stops continuous capture.
3. Drag the toolbar slider, use the arrows or select a row. The first event is 1. Continuous updates keep the selected ordinal and clamp it to the last available event if the recording shrinks.
4. Click a pass header to collapse or expand it. Drag the divider to resize the panes. Search matches event types, names, pipelines, materials, shaders and resources, ignoring case. Filtering affects the list only. Arrows and the slider still use the full sequence.

For example, search for `drawindexed` and select a result. The right pane shows its original number, index and instance counts, and captured bindings. Clearing the search brings that event into view. The slider reaches the last event even in recordings with more than 500 events.

## Inspect and copy an event

After **Enable**, the first nonempty recording selects its last event. Later recordings keep the selected ordinal. A single **Capture** leaves the selection at its current ordinal when possible.

Collapse **Output**, **Details**, **Textures** and **Buffers** independently. Click a property row to copy its value or **Copy** to copy an entire group. **Copy Event Info** includes the event number and all property groups, even when collapsed. For example, select a draw with texture bindings, collapse Textures and copy the full event. The pasted text still includes the captured texture names.

## Inspect attachments and pixels

1. Keep the view rendering after **Capture**, or click **Disable** to freeze a continuous capture. Verify Frame, Command buffer and Queue in **Details**.
2. In **Output**, select a color attachment (RT 0, RT 1 and so on), Depth or Stencil. The list follows the actual pass attachments. Stencil requires a depth/stencil format. Selecting an attachment runs replay. After selecting a different event, click **Replay** for that event.
3. Click R, G, B or A for grayscale, then click the same channel again for RGB. Drag the left and right handles under **Levels** for black and white, or type a value at either end and press Enter. White must exceed black. Levels move to a second row in a narrow pane. **Reset** restores RGB and the 0 to 1 range. At default levels 0.5 appears as 128. Depth uses device values and stencil is divided by 255.
4. **Pass target** may include draws after the selected event. **Replay** uses the cloned replay target. **Recapture** requests the next submission. Changing the scene may put a different draw at that ordinal.

## Inspect mesh and shader data

Expand **Meshes** on a draw to inspect vertex capacity, stride, index format, attribute slots and offsets. **Shader Properties** lists descriptor sets, binding slots, resource sizes, push constants and constant buffer members from pipeline reflection. Stop continuous capture and click **Read buffer values** for the first 16 vertices as raw words, up to 32 indices and reflected uniform values from readable resources. **Refresh buffer values** reads them again. A single buffer read is limited to 1 MiB.

## Limits

- Display conversion covers single-sample RGBA8, RGBA16F and RGBA32F color, Depth32F and Depth24Stencil8 depth, and Depth24Stencil8 stencil. Conversion is limited to 16777216 pixels. Readback and replay wait for GPU work.
- Submission order does not imply GPU completion order across queues. Replay retains commands and bindings but does not freeze every external input, prior frame or mutable buffer at event time. Buffer values reflect the resource at read time. Use [RenderDoc](../quality/profiling.md) for offline device captures.
