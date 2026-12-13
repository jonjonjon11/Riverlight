# Meridian Commons

An open-air training court where two players can meet, practise, and follow a line of lanterns into the city. The north gate frames a brass armillary. A player on the court can line up its glowing markers with the horizon and see how the apparent alignment changes from the bridge.

![An illuminated circular court seen from the south bridge](Lantern-Walk.png)

This is an original **3D design study**. The images are Blender renders. The proposed interaction, lighting setup and traversal still need an Unreal implementation.

## Open the study

- [Meridian-Commons.blend](Meridian-Commons.blend) contains the complete editable scene. Blender 4.5.9 reopens 73 meshes in 10 collections, 43 lights, three cameras and the procedural material graphs. All geometry, surfaces, planting, sky and lighting were built directly for this study. The scene uses no linked asset libraries or external textures.
- [Meridian-Commons.glb](Meridian-Commons.glb) contains the foreground assembly with the water plane, four bridges, architecture and planting. Its 65 meshes, 22 materials and 505,584 triangles were checked by reimporting into a clean Blender scene. The Blender file holds the backdrop, particles frozen in the air, camera setup and lighting. The GLB carries material approximations. Recreate the animated water, surface grain, sky and bloom in the engine.
- The [overhead layout](Four-Crossings.png) shows the four approaches. The [north threshold](North-Threshold.png) shows the instrument and exposed timber connections. The [lantern line exercise](Quiet-Partner-Exercise.md) is a short partner study for two people, standing or seated, with no required sound.

## Build at human scale

The Blender origin sits at the centre of the court on the walking surface. Coordinates below use metres, positive Y toward the north gate and positive Z up. The GLB uses the glTF Y-up convention. Check one metre against 100 Unreal units after import.

| Feature | Dimension or position |
| --- | --- |
| Court | Paving extends 11.53 m from the origin. The bright practice boundary has a 7.51 m radius. |
| Bridge | 12.30 m structural span and 5.89 m overall width. The stone paving is 5.43 m wide. Reserve a 4.60 m uninterrupted central lane between the path lanterns. |
| Floor and water | Walking surface at Z 0. Water at Z −0.87 m. The stone joints and inlay are visual details. |
| North gate | Centre at (0, 9.82, 0). The outer roof tips span 13.22 m and the ridge reaches 10.16 m. |
| Alignment instrument | Pivot at (0, 10.14, 3.84). The illuminated wheel is about 5.82 m across. The brace tips extend beyond that diameter. |

## Reusable meshes

Each download has its own local pivot. The dimensions below were measured after opening the individual GLBs in Blender.

| Component | Pivot and size | Triangles |
| --- | --- | ---: |
| [Copper lantern](Modules/Copper-Lantern.glb) | Foot centre, 1.77 m tall | 2,776 |
| [Bridge deck](Modules/Bridge-Deck.glb) | Court end at floor height, extends 12.30 m along Blender −Y | 21,756 |
| [Meridian gate](Modules/Meridian-Gate.glb) | Centre of the post layout at floor height, 13.22 × 6.82 m footprint | 44,996 |
| [Orrery](Modules/Orrery.glb) | Centre of rotation, 7.52 m across the brace tips | 10,212 |
| [Cherry garden](Modules/Cherry-Garden.glb) | Island centre at court height, planter extends down 1.30 m | 14,898 |

## First playable test

1. Place the court and a single bridge in a test level. Use a simple flat collision surface and separate rail boxes. Keep trim, petals, water highlights and inlay clear of character collision. Confirm a character can cross each seam, turn around with the game camera and return.
2. Treat the displayed armillary as a **closed position**. Its diagonal braces cross the route. For the open position, retract the braces and move the visible wheel out of the travel lane. Check a continuous 4.60 m wide, 3 m high clearance before inviting the player through. Provide an equivalent bypass while the instrument is occupied.
3. Give the two markers independent rotation controls and a reset. Let one player align the markers from the central flower while another watches from a side position. Let them swap places. Explain that the observed angle depends on viewpoint. The decorative orbits are illustrative.
4. Use mesh instances for repeated lanterns and tree groups. Use shared emissive materials and a few local lights near the camera. Measure the quiet court and a crowded crossing separately. The 43 Blender lights describe the target image.
5. Preserve the amber and turquoise contrast with distinct shapes, audible feedback and a low-motion setting. Check the approach in ordinary desktop play, then qualify any headset or network behavior independently.

![Bird’s-eye view of the bridge layout, planting and practice ring](Four-Crossings.png)

![View through the copper armillary toward the water](North-Threshold.png)
