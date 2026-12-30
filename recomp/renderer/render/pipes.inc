// Every pipe there is: shaders with the states they draw with. Read by pipes.h, by both halves that talk to a card, and by
// tools/direct3d_shaders.py, so one line stays one line and has all fourteen parts.
// PIPE(id, name in the log, vertex shader, fragment shader, vertices, mix, target, depth, stencil, choice 0, choice 1, shape, hides, sees)

// surfaces: one a material class, the ones with holes apart (a discard costs all pixels their early depth test)
PIPE(solid, "solid", solid_vert, solid_frag, mesh, replace, scene, nearer, write, 0, 0, triangles, nothing, view)
PIPE(solid_cut, "solid with holes", solid_vert, solid_frag, mesh, replace, scene, nearer, write, 1, 0, triangles, nothing, view)
PIPE(road, "road", road_vert, road_frag, mesh_lit, replace, scene, nearer, write, 0, 0, triangles, nothing, view)
PIPE(road_cut, "road with holes", road_vert, road_frag, mesh_lit, replace, scene, nearer, write, 1, 0, triangles, nothing, view)
PIPE(road_added, "road's shine, added", road_vert, road_frag, mesh_lit, over, scene, nearer, none, 0, 1, triangles, nothing, view)
PIPE(lit, "lit", lit_vert, lit_frag, mesh_lit, replace, scene, nearer, write, 0, 0, triangles, nothing, view)
PIPE(lit_cut, "lit with holes", lit_vert, lit_frag, mesh_lit, replace, scene, nearer, write, 1, 0, triangles, nothing, view)
PIPE(paint, "paint", lit_vert, lit_frag, mesh_lit, replace, scene, nearer, write, 0, 1, triangles, nothing, view)
PIPE(paint_cut, "paint with holes", lit_vert, lit_frag, mesh_lit, replace, scene, nearer, write, 1, 1, triangles, nothing, view)
// the same on a car whose side mirrors shade it
PIPE(lit_shaded, "lit, side mirrors", lit_shaded_vert, lit_shaded_frag, mesh_lit, replace, scene, nearer, write, 0, 0, triangles, nothing, view)
PIPE(lit_shaded_cut, "lit, side mirrors, with holes", lit_shaded_vert, lit_shaded_frag, mesh_lit, replace, scene, nearer, write, 1, 0, triangles, nothing, view)
PIPE(paint_shaded, "paint, side mirrors", lit_shaded_vert, lit_shaded_frag, mesh_lit, replace, scene, nearer, write, 0, 1, triangles, nothing, view)
PIPE(paint_shaded_cut, "paint, side mirrors, with holes", lit_shaded_vert, lit_shaded_frag, mesh_lit, replace, scene, nearer, write, 1, 1, triangles, nothing, view)
PIPE(sky, "sky", sky_vert, sky_frag, mesh, replace, scene, at_least, none, 0, 0, triangles, nothing, view)
PIPE(sky_over, "sky, over the rest of it", sky_vert, sky_frag, mesh, over, scene, at_least, none, 1, 0, triangles, nothing, view)
PIPE(blend, "see-through", blend_vert, blend_frag, mesh, over, scene, nearer, none, 0, 0, triangles, nothing, view)
PIPE(glass, "glass", lit_vert, glass_frag, mesh_lit, over, scene, nearer, none, 0, 0, triangles, nothing, view)
PIPE(particle, "particle", particle_vert, particle_frag, particle, over, scene, nearer, none, 0, 0, strip, nothing, view)
PIPE(particle_soft, "soft particle", particle_vert, particle_frag, particle, over, scene, nearer, none, 1, 0, strip, nothing, view)
PIPE(particle_small, "soft particle, small", particle_vert, particle_frag, particle, over, smoke, none, none, 1, 0, strip, nothing, view)
PIPE(ribbon, "ribbon", ribbon_vert, blend_frag, ribbon, over, scene, nearer, none, 0, 0, triangles, nothing, view)
// what the game makes itself and is solid
PIPE(ribbon_solid, "solid ribbon", ribbon_vert, blend_frag, ribbon, over, scene, nearer, write, 0, 0, triangles, nothing, view)
PIPE(particle_solid, "solid particle", particle_vert, particle_solid_frag, particle, over, scene, nearer, write, 0, 0, strip, nothing, view)
PIPE(sun, "sun", sun_vert, sun_frag, sun, over, scene, at_least, none, 0, 0, strip, nothing, view)
PIPE(ground_shade, "shade on the ground", ground_shade_vert, ground_shade_frag, ground_shade, over, scene, behind, world_only, 0, 0, triangles, front, view)

PIPE(shadow_cast, "shadow, cast", shadow_cast_vert, shadow_cast_frag, mesh_place, largest, shade, none, none, 0, 0, triangles, nothing, cast)
PIPE(shadow_cast_cut, "shadow, cast with holes", shadow_cast_cut_vert, shadow_cast_cut_frag, mesh_holes, largest, shade, none, none, 0, 0, triangles, nothing, cast)
PIPE(shadow_box, "shadow, laid", shadow_box_vert, shadow_box_frag, shadow_box, over, scene, behind, world_only, 0, 0, triangles, front, screen)
PIPE(shadow_lamps, "lamps' shadows, laid", shadow_lamps_vert, shadow_lamps_frag, corners, over, scene, behind, world_only, 0, 0, triangles, front, lamps)

PIPE(ao, "occlusion", full_screen_vert, ao_frag, none, replace, shade, none, none, 0, 0, triangles, nothing, screen)
PIPE(ao_blur, "occlusion, smoothed", full_screen_vert, ao_blur_frag, none, replace, shade, none, none, 0, 0, triangles, nothing, screen)
PIPE(air_shaded, "air with shade", full_screen_vert, air_frag, none, air, scene, behind, world_only, 1, 0, triangles, nothing, screen)
PIPE(air_plain, "air", full_screen_vert, air_frag, none, air, scene, behind, others_only, 0, 0, triangles, nothing, screen)
PIPE(air_sky, "air, over the sky", full_screen_vert, air_frag, none, air, scene, at_least, none, 0, 0, triangles, nothing, screen)

PIPE(smaa_edges, "edges, found", smaa_edges_vert, smaa_edges_frag, none, replace, edges, none, none, 0, 0, triangles, nothing, screen)
PIPE(smaa_weights, "edges, weighed", smaa_weights_vert, smaa_weights_frag, none, replace, weights, none, none, 0, 0, triangles, nothing, screen)
PIPE(bloom_bright, "bloom, bright", full_screen_vert, bloom_bright_frag, none, replace, glow, none, none, 0, 0, triangles, nothing, screen)
PIPE(blur_line, "blur", full_screen_vert, blur_line_frag, none, replace, glow, none, none, 0, 0, triangles, nothing, screen)
PIPE(smoke_depth, "small smoke's depth", full_screen_vert, smoke_depth_frag, none, replace, distance, none, none, 0, 0, triangles, nothing, screen)
PIPE(smoke_over, "small smoke, laid over", full_screen_vert, smoke_over_frag, none, over, scene, none, none, 0, 0, triangles, nothing, screen)
// the soft picture over what is out of focus
PIPE(focus, "focus", full_screen_vert, focus_frag, none, over, scene_alone, none, none, 0, 0, triangles, nothing, screen)
// this picture over what is kept of the ones before; that, shown
PIPE(trail, "trail", full_screen_vert, trail_frag, none, over, smoke, none, none, 0, 0, triangles, nothing, screen)
PIPE(trail_shown, "trail, shown", full_screen_vert, trail_frag, none, replace, scene_alone, none, none, 1, 0, triangles, nothing, screen)
// how far things that move by themselves have come since the picture before; the picture out of itself and the ones before
PIPE(moved, "things' ways", moved_vert, moved_frag, thing, replace, shade, none, none, 0, 0, triangles, nothing, screen)
PIPE(joined, "edges, out of the pictures before", full_screen_vert, joined_frag, none, replace, smoke, none, none, 0, 0, triangles, nothing, screen)
// the edges' last step into a picture of the same kind
PIPE(smooth_picture, "edges, smoothed", full_screen_vert, compose_frag, none, replace, scene_alone, none, none, 1, 0, triangles, nothing, screen)
// into the window
PIPE(compose, "finish", full_screen_vert, compose_frag, none, replace, window, none, none, 0, 0, triangles, nothing, screen)
PIPE(compose_smooth, "finish with smooth edges", full_screen_vert, compose_frag, none, replace, window, none, none, 1, 0, triangles, nothing, screen)
PIPE(compose_sharp, "finish, sharper", full_screen_vert, compose_frag, none, replace, window, none, none, 0, 1, triangles, nothing, screen)
// into a picture of the world's size, for `photo`; that one with a photograph's look, into the window
PIPE(composed, "finish in a picture", full_screen_vert, compose_frag, none, replace, scene_alone, none, none, 0, 0, triangles, nothing, screen)
PIPE(composed_smooth, "finish in a picture, smoothed", full_screen_vert, compose_frag, none, replace, scene_alone, none, none, 1, 0, triangles, nothing, screen)
PIPE(composed_sharp, "finish in a picture, sharper", full_screen_vert, compose_frag, none, replace, scene_alone, none, none, 0, 1, triangles, nothing, screen)
PIPE(photo, "photograph", full_screen_vert, photo_frag, none, replace, window, none, none, 0, 0, triangles, nothing, screen)

PIPE(quad, "quad", quad_vert, quad_frag, quad, over, window, none, none, 0, 0, triangles, nothing, quads)
PIPE(quad_take, "quad, taken away", quad_vert, quad_frag, quad, take, window, none, none, 0, 0, triangles, nothing, quads)
// where its alpha is more than 1: first the one, then the other (step.h, PlannedQuad::Lay)
PIPE(quad_turn, "quad, past whole", quad_vert, quad_frag, quad, turn, window, none, none, 1, 0, triangles, nothing, quads)
PIPE(quad_least, "quad, past whole, the least of it", quad_vert, quad_frag, quad, largest, window, none, none, 0, 1, triangles, nothing, quads)
// in a view, behind its world
PIPE(quad_behind, "quad behind the world", quad_vert, quad_frag, quad, over, scene, at_least, none, 0, 0, triangles, nothing, quads)
// in a view, over its world but not over its cars
PIPE(quad_round, "quad round the cars", quad_vert, quad_frag, quad, over, scene, none, world_only, 0, 0, triangles, nothing, quads)
// the finished picture in the player's own colours
PIPE(grade, "colours", full_screen_vert, grade_frag, none, replace, window, none, none, 0, 0, triangles, nothing, screen)
// the finished picture into a window that shows more than white
PIPE(bright, "past white", full_screen_vert, bright_frag, none, replace, screen, none, none, 0, 0, triangles, nothing, screen)

// COMPUTE_PIPE(id, name in the log, shader, sees)
COMPUTE_PIPE(cull, "cull", cull_comp, cull)
COMPUTE_PIPE(cull_count, "cull, count", cull_count_comp, cull)
COMPUTE_PIPE(cull_emit, "cull, emit", cull_emit_comp, cull)
COMPUTE_PIPE(gather, "gather", gather_comp, gather)
COMPUTE_PIPE(pyramid, "depth pyramid", pyramid_comp, image)
COMPUTE_PIPE(ao_ladder, "occlusion, ladder", ao_ladder_comp, image)
COMPUTE_PIPE(skin, "skin", skin_comp, skin)
COMPUTE_PIPE(cloth, "cloth", cloth_comp, skin)
