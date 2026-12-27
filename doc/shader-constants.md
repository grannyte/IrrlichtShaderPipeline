# Shader constants of a material

`SMaterial::Constants` holds every constant buffer that the shaders of a material declare: the values, and the buffers on the
device. Objects with one material type each have their own, any thread can set the values, and drawing the object needs no
callback. A draw or dispatch writes the values that have changed since the last one and binds the other buffers as they are.
It works the same on the Direct3D 11, Direct3D 12 and Vulkan drivers, for graphics, mesh, compute and ray tracing materials.

```cpp
video::SMaterial& material = node->getMaterial(0);
material.MaterialType = (video::E_MATERIAL_TYPE)type;	// of addHighLevelShaderMaterial() and the like
driver->createMaterialConstants(material);		// all 0
material.Constants.set("tint", &tint.r, 4, video::EST_PIXEL_SHADER);
```

`createMaterialConstants()` returns false, and leaves the material without constants, for a built-in material type and on
the other drivers.

## Setting values

- `set()` takes an id or a name, and the count of values like the setters of `IMaterialRendererServices`. `getID()` gives the
  id, which is the same for all materials of the type.
- `setBuffer()` copies a struct over a whole constant buffer, or over a part of it from a byte offset; the struct is laid out as
  in the shader.
- `setRegisters()` copies 4 floats per register, by the number of the first one, as in Direct3D 9. The registers are those of the
  variables outside of any `cbuffer`, or else of the buffer at the first register.
- A `core::matrix4` can be given as it is: `mul(vector, matrix)` in HLSL then does what the matrix does in the engine. This
  holds for `float4x4`, `float3x4`, `float4x3` and `float3x3`, and for each matrix of an array. A matrix always takes 16
  floats of the source. `setBuffer()`, `setRegisters()` and matrices of integers are not transposed.
- In Vulkan one register is one buffer for all the stages. In Direct3D each stage has its own, so what two stages read is
  set for both. Code that sets it for both works everywhere.
- A copy of a material has values and buffers of its own. Assigning to a material that has constants of the same type keeps
  its buffers, so where the values are the same nothing is written.
- The driver takes the values when it draws, not in `setMaterial()`: what is set in between counts.

Looking up a name is slow: keep the id. With it all setters are a copy, and the fewer calls the better: one `setBuffer()` for a
whole buffer beats a `set()` for each variable. `setBuffer()` with an offset and `setRegisters()` are for a layout that does not
change any more.

The setters of `IMaterialRendererServices` do the same in a callback: those by id, `setShaderConstantBuffer()`, and those by
register (`setVertexShaderConstant(data, startRegister, count)` and so on).

Setting what is there already changes nothing, so nothing is written for it. Constants that change with every draw belong in a
`cbuffer` of their own, apart from those that stay: a buffer is written as a whole. `getUploadCount()` says how often that has
happened for a material.

Constants that the application gave a material count in `SMaterial::operator!=`, like any other member.

## With a callback

The setters that an `IShaderConstantSetCallBack` calls in `OnSetConstants()` set the constants of the material that is being
drawn, the object that was given to `setMaterial()`. The values are there after the draw, and a buffer whose values the callback
does not change is not written again.

| Material | What the shader gets |
| --- | --- |
| `Constants`, no callback | the values of the material |
| `Constants` and a callback | the values of the material, and over them what the callback sets. It stays in the material |
| no `Constants`, a callback | what the callback sets. What it leaves out is from the last such draw of the type in that context |

In the last case the material gets `Constants` from its first draw. As long as the application does not set any of them itself,
they do not count when materials are compared, and each draw starts from the last values of the type: a callback that sets some
things only when they change works as it always did. With the first `set()` they are the application's, as after
`createMaterialConstants()`.

The callback is one object for all threads that record. A member that `OnSetMaterial()` writes and `OnSetConstants()` reads is
then not safe; values that belong to an object are better in its `Constants`.

Constants belong to the shaders they were made for. After a change of `MaterialType`, those that the application set need a new
`createMaterialConstants()`; until then they are not used, and the log says so once. Those from drawing are replaced by the next
draw.

## Threads

Several threads may at the same time

- set the constants of different materials, also of copies of one material,
- draw the same material into different deferred contexts, also where a callback sets its constants for each draw. They take turns,
  each from its callback until the buffers are bound. Only the application may not set them meanwhile.

`driverChecks.exe <driver> constants` does both, see `tests/driverChecks`.

## In the drivers

`SShaderConstantLayout` is what a compiled material knows of its constants: the buffers and variables of each stage, and where
their values are in one block of memory. The driver fills it in from the reflection of the shaders and never changes it again.
`IMaterialRenderer::getConstantLayout()` returns it.

`SMaterialConstants` refers to an `SMaterialConstantBlock`: the values, a version for each constant buffer, and for each context
that drew the material the buffers it did that with. The setters compare, and give a buffer a new version only when its values
are different; a draw compares versions, not values. The copy of the material that a driver keeps, `SDrawnMaterial`, refers to
the same block; every other copy of a material gets a new one.

`CShaderConstantRecorder`, one for each driver object and deferred context, decides which block a draw is made with, by the
table above. A callback may draw something else before it is done. `CShaderConstantServices` implements the setters of
`IMaterialRendererServices` on top of it, and `getAddress()` says what to bind for a constant buffer that a shader declares:

- Values that are the same as in the last draw of the material are in a buffer of the material. It is written once, when they
  have stayed the same for one draw, and only bound from then on.
- Values that are new go through memory that the materials share. Most of these change with every draw, such as a world matrix,
  and would be new again the next time. Writing over a buffer of each object instead took up to twice as long per draw on
  Direct3D 11.

The memory of the materials is from a `CConstantHeap`, one for each context:

- Direct3D 11 writes over a buffer (`D3D11_MAP_WRITE_DISCARD`), and what was recorded before keeps the old values. The shared
  memory is one buffer for each that the material type declares. A deferred context writes what it uses again in each recording,
  as nobody knows what is in the buffers when it is executed.
- Direct3D 12 and Vulkan never write over memory that a command may read. A buffer of a material that has to change is another
  one, and the old one is free again when the device is done with everything that used it. `startRecording()` numbers the
  frames and says which one that is. The shared memory is that of the frame.

A compute or ray tracing material is one like any other. On Direct3D 12 and Vulkan its dispatches do not always go with the
draws: some are submitted ahead of the frame, and those between `beginQueue(EGQ_COMPUTE)` and `endQueue()` to another queue. The
device gets done with each of these at its own time, so `SConstantUses` has a number for each, and `getAddress()` is told where
the dispatch goes and which memory is good for values that are new there.
