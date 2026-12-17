# Sprite Sorting

Add `Rendering/Sorting Group` to an existing object to sort that object and its descendant Sprites, transparent Meshes and particles as one group. The group's Sorting Layer and Order in Layer decide the group's order against other objects, while members keep their own ordering inside the group. A larger Order is drawn later.

The group's Transform origin determines the distance for the whole group. Nested groups keep their internal order; enabling `Sort At Root` lets a nested group take part in the outer ordering directly. With the Sorting Group disabled, its descendants continue to participate in the enclosing group or in ordinary sorting.

The Camera uses view depth by default. A top-down scene can set `Transparency Sort Mode` to `Custom Axis` and `Transparency Sort Axis` to `(0,1,0)`; higher Y is then drawn first and lower Y appears in front. The sort axis is normalized, and a zero or non-finite axis is rejected.

The Sprite Renderer's `Sort Point` defaults to `Center`. Setting it to `Pivot` sorts by the Sprite's Transform origin, which suits characters positioned by a foot pivot. The sort point does not change the asset's own pivot or geometry.

`Assets/Scenes/SortingValidation.scene` in the existing TestProject provides four comparison areas. In the Game View or a standalone Player, the four overlap centers must read green, red, green, red from left to right, showing a group behind an external object, a group in front, Center and Pivot respectively. Two of the groups come from `Assets/Prefabs/SortingGroup.prefab`; the `sprite-sorting-validation` Build Profile produces a standalone package for them.

Editing scene objects during Play uses a temporary runtime Undo history; Stop restores the state the objects had when Play began. Existing Windows validation covers property commits, saving and reopening, Play edits and Stop restoration. Real desktop mouse operation of the new sorting controls, other platforms and other backends are still pending.
