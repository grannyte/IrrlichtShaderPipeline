# Shader constants of a material

`SMaterial::Constants` holds the values of every constant buffer that the shaders of a material declare. Objects with one
material type each have their own values, any thread can set them, and drawing the object needs no callback. It works the
same on the Direct3D 11, Direct3D 12 and Vulkan drivers, for graphics, mesh, compute and ray tracing materials.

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
- A copy of a material has values of its own. They share memory until one of them is set.

Looking up a name is slow: keep the id. With it all setters are a copy, and the fewer calls the better: one `setBuffer()` for a
whole buffer beats a `set()` for each variable. `setBuffer()` with an offset and `setRegisters()` are for a layout that does not
change any more.

The setters of `IMaterialRendererServices` do the same in a callback: those by id, `setShaderConstantBuffer()`, and those by
register (`setVertexShaderConstant(data, startRegister, count)` and so on).

Each change makes the material different from the one before it (`SMaterial::operator!=`), like any other member.

## With a callback

A material type with an `IShaderConstantSetCallBack` can be drawn with and without `Constants`:

| Material | What the shader gets |
| --- | --- |
| no `Constants` | what the callback sets. What it leaves out stays from the last such draw of the type in that context |
| `Constants`, no callback | the values of the material |
| `Constants` and a callback | the values of the material, and over them what the callback sets for this draw |

The last one suits a callback that adds the transformations. It writes to a copy: the material is not changed, so several
contexts can draw one material at once.

The callback is one object for all threads that record. A member that `OnSetMaterial()` writes and `OnSetConstants()` reads is
then not safe; values that belong to an object are better in its `Constants`.

Constants belong to the shaders they were made for. After a change of `MaterialType` they need a new
`createMaterialConstants()`; until then they are not used, and the log says so once.

## Threads

Several threads may at the same time

- set the constants of different materials, also of copies of one material,
- draw the same materials into different deferred contexts, as long as nobody sets them meanwhile.

`driverChecks.exe <driver> constants` does both, see `tests/driverChecks`.

## In the drivers

`SShaderConstantLayout` is what a compiled material knows of its constants: the buffers and variables of each stage, and where
their values are in one block of memory. The driver fills it in from the reflection of the shaders and never changes it again.
`IMaterialRenderer::getConstantLayout()` returns it, and `SMaterialConstants` is such a block with its layout.

`CShaderConstantRecorder`, one for each driver object and deferred context, decides which block a draw is made with, by the
table above. `CShaderConstantServices` implements the setters of `IMaterialRendererServices` on top of it. The three drivers share
both; only the upload of the block is their own.
