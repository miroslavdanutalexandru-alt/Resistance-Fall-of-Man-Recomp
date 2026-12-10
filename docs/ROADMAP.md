# Roadmap

What's planned after the 0.4.0 beta. Nothing here has a date; priorities depend on what testers report. Some items need a lot of reverse engineering first, so they may take long or turn out not to be possible.

## Stability and testing

- Reproduce and fix falling through the floor.
- Reach and test the Rollers level and the levels after Cheddar Gorge, using testers' reports and logs.
- Confirm the many 0.4.0 fixes marked *not yet tested in game* (frame pacing, Grimsby Cathedral safety net, shadow flicker, FSR sky ghosting and others).

## Visual quality

- Fix the remaining rare FSR ghosting, the stray triangles in out-of-bounds water, and the Auger see-through shimmer (its fix is turned off for now because it made the screen flicker).
- Reduce the remaining Frame Generation artifacts.

## Performance

- Reduce dips in heavy areas, which come from the game's chained SPU jobs, and the audio crackle that comes with them.

## Remaster ideas (from the remaster backlog)

Already done in 0.4.0 (all opt-in): motion blur, colour grading (LUTs), headphone 3D audio, full dynamic range, Sixaxis motion, DualSense adaptive triggers, remaster options in the F10 menu, the handheld preset and benchmark comparison. Still open:

- **Free-camera photo mode.** The F7 photo mode already pauses the game and hides the HUD; moving the camera freely needs the game's camera data to be found first.
- **Contact shadows** and **volumetric fog / god rays.** Not built yet: the direction of the sun and main light can't be read reliably from the game so far.
- **Number keys 1-9 for weapons.** The weapon wheel works; picking a weapon by number needs the game's inventory to be decoded.
- **No letterbox bars in cutscenes.** In this game the bars are part of the movies and the cutscene camera, so they can't simply be switched off.
- **Background box behind subtitles** and recolouring the game's own reticle: the HUD pieces can't be identified reliably yet (the port's own crosshair options already exist).
- **Full-rate animation for distant characters:** no animation slow-down for distant characters has been found in the game code yet.
- **Skin shading (subsurface scattering)** and a more precise depth buffer: researched, not possible safely yet.
- **Shell casings and bullet holes that stay longer.**
- **Ray-traced shadows and reflections:** possible as a research project (several weeks of work), not a near-term feature.

## Features

- **Online co-op** through community servers (PS Rewired / RPCN). Online custom games are already in the launcher as an experiment.
- **Split-screen across two monitors**, with one player on keyboard and mouse and the other on a controller (local split-screen co-op already works).
- Possibly one launcher for all three Resistance ports.
