# Fireplace

A campfire screensaver for Windows, made for a 5120x1440 super-ultrawide monitor. It runs at any resolution and on several monitors.

- **The scene** is a ring of field stones on a lakeshore, between two tall spruces and two young ones. A fallen trunk lies by the fire, with a stump, mossy rocks, ferns and dry branches about. Across the still water is a forest of spruce, pine and birch, with hills and mountains behind.
- **Every start is a little different.** Where the spruces, the trunk, the stump, the rocks, the ferns and the branches stand, the stones of the ring, the stretch of far shore and hills you look across at, and the stars, with the Milky Way crossing the sky somewhere new, are all drawn afresh each time.
- **The fire** is a real-time fluid simulation on the GPU.
  - Flames rise off the logs, curl and flicker.
  - Smoke rises and thins out in the air.
  - Sparks fly when resin pockets pop, and drift up into the night.
- **The logs** have physics.
  - They are oak, birch and pine. Most are split quarters, and some are rounds that taper a little, as a trunk does.
  - They burn down slowly, char, crack and glow.
  - They break, settle and sometimes slip down the pile. Now and then one rolls out of the ring or bounces off the stones.
  - Over the hour the fire dies back to a bed of embers.
- **Visitors** come to tend the fire about once an hour, give or take a quarter.
  - They are realistic 3D people (see [The people](#the-people)), with skinned bodies, hands that grip and faces that frown, wink, squint and pucker.
  - They bring an armful of logs, toss them on the fire and go.
  - They notice a log lying out of the fire. They walk round it rather than through it, then go back for it, squat to take it by the ends, carry it to the ring and toss it in. One still burning is left until it cools.
  - Most of them do something silly first: scratch, fart (the fire flares up), warm their backside, stretch or blow you a kiss.
  - Some come right up to the screen, peer out at you with a puzzled look, and tap on the glass.
  - The visitors are a man in his briefs, a man in a vest and shorts, a lumberjack and a grandpa in a tweed jacket. There are also three women, two in lingerie (red or black) and one in a vest top and shorts.
- **Little dogs** come by at night, every 8 to 25 minutes while it is dark (see [The dogs](#the-dogs)).
  - Two of them trot in from either side and nose about the ground, the props and the ring of stones.
  - They notice each other, touch noses and circle to sniff each other's rear. Then one mounts the other and humps away. The one underneath looks round at it, then out at you, with a look. Then it gets off and they scurry off.
  - With the cheeky gags off they play instead: a play bow, then a run.
  - Night only, so mostly you see their shapes, rimmed by the firelight, against the lake. They run off if a visitor comes.
  - The breeds are a terrier, a dachshund, a chihuahua, a corgi, a pug and a beagle, in black, dark brown, charcoal, brindle or tan.
- **Day and night** follow each other at the pace you choose: a whole day in 10 minutes, 30 minutes, an hour (the default) or 2 hours, or 24 hours in step with the clock. It always starts at the time on the clock.
  - By day the sun crosses the sky, the sky is lit by real atmospheric scattering, and the lake mirrors the far shore and glitters in the sun.
  - In the morning the sun comes up over the forest behind the camp and lights the shore from behind you.
  - At sunset the sky turns orange behind the trees, straight ahead over the lake.
  - The daylight never jumps, whatever the pace: as the sun clears the treetops or sinks into them its light fades in or out over ten seconds or more, even in a 10-minute day.
  - At night the stars come out, with the Milky Way and the moon in its true phase. The moon lays a path of light on the water.
  - Every minute or two after dark a shooting star crosses the sky, and now and then a bright fireball.
  - A breeze comes and goes, ruffling the lake.
- **The camera** stays close on the fire. When a visitor is due it slowly pulls back to show the whole shore, and it moves in again after they have gone.
- **The light is ray-traced.** The flames cast soft, flickering shadows of the stones and the visitors. The sun and the moon light the scene and cast the shadows of the visitors and the trees, and the sky lights everything from all round.
- **It is silent**, so you can play music behind it. The keyboard's volume keys and volume knob change the music's volume without ending the screensaver.

## Build

You need Visual Studio 2019 or 2022 with the *Desktop development with C++* workload. That includes the Windows SDK and the `fxc` shader compiler. `vswhere` finds the install, so no paths need setting up.

```
build.cmd
```

The build creates `build\Fireplace.scr` and `build\Fireplace.exe`. They are the same program under two names.

The program is Windows-only, because it uses Direct3D 11 and the screensaver interface. The GPU must support Direct3D feature level 11.0.

The 3D people come from `assets\people.pak`, the photo textures of the ground, the stones and the logs from `assets\room.pak`, and 3D props from `assets\props.pak`. All three come with the source and are compiled into the program as resources, so building does not need Python.

## The people

The visitors are [Microsoft Rocketbox](https://github.com/microsoft/Microsoft-Rocketbox) avatars, under the MIT licence (see `assets\LICENSE-Rocketbox.txt`). `tools\people.py` converts them into `assets\people.pak`:

```
python tools\people.py fetch     downloads the cast's FBX files and textures into build\rocketbox
python tools\people.py bake      writes assets\people.pak (about 26 MB)
```

It needs Python 3.8 or later with numpy and Pillow, and is only needed to change the cast. The cast list is `CAST` in `tools\people.py`. Which visitor wears which model is set in `visitor_model_for` in `src\character.cpp`.

At run time:

- The visitors' scripted skeletons drive the models.
  - Arms and legs are re-solved with the model's own bone lengths, so hands land where the script puts them.
  - They walk heel to toe: a foot comes down heel first with its toes up, lies flat, then peels off onto the ball of the foot, toes flat on the ground, and swings through a few centimetres clear of it. The hips dip as the weight passes from foot to foot, so both feet stay planted for the whole of each step.
  - Walking, the hips shift over the foot that carries the weight and turn with the stride, and the shoulders turn against them. Each arm swings like a pendulum against the opposite leg, its elbow bending more in front. The body leans into the walk, further while speeding up, and the head holds steady.
  - Nobody stands dead still. They breathe, their weight drifts from foot to foot every few seconds, their head moves a little and their eyes dart about. In a turn the eyes and head go first, then the shoulders, then the hips.
  - Moves ease in and out the way people move a limb, and a bend settles rather than stopping dead. In a two-handed move one hand starts a moment after the other. Each visitor draws their own arm swing, breathing pace, elbow bend and leading hand.
  - A hand travels on an arc about its shoulder, not in a straight line, and goes up in front, or out to the side when it goes above the head. With the hand above the shoulder the elbow points out to the side, not back behind the head.
  - Raising an arm raises the collarbone too, up to 40 degrees with the arm overhead, and reaching forward brings the shoulder forward. Without that the arm swung up from a shoulder that stayed put, and the skin folded into a corner there.
  - The scripts turn each palm (down, in or up) and bend each wrist: palms up under the logs and in a shrug, flat on the hips and thighs, open for a wave, down on the crown to scratch the head, towards the face with the fingertips on the lips to blow a kiss, and forward with the forearm across the forehead to wipe the brow. Half of the turn runs down the forearm, so neither the elbow nor the wrist twists the whole way. A hand trails its forearm a little and flops back as the arm stops.
  - Relaxed fingers curl a little more towards the little finger and fan out as the hand opens. Scratching works the fingers, and fanning and waving work the wrist.
  - The face controls drive the models' facial blend shapes.
  - A visitor finds a way round the ring and any log on the ground, and the way bends round its corners. A big turn takes its time. Both were needed to keep the feet from jumping: the walk places them along the way the body moves.
  - To pick a log off the ground they squat deep and bend the back nearly level, deeper for shorter arms. The models bend the lower spine only part of the way, and a shallower crouch left the hands 20 to 30 cm short. The palms land on the log, and it stays where it lay until it is lifted, so it does not jump into the hands.
- A model is loaded on a background thread.
  - The next visitor is chosen five seconds before they are due, so the load (about a tenth of a second) is finished before they walk in.
  - The two most recent models stay loaded.

## The dogs

The dogs are made in `src\dog.cpp`, with no models or textures.

- Each dog is about thirty distance primitives (ellipsoids and tapered capsules), drawn by the same ray-marched pass as the visitors' stand-in figures (`shaders\character.hlsl`). The breed sets the proportions: height, length, how much of it is leg, head, muzzle, ears (pricked or floppy) and tail.
- The coats are real albedos, black to tan. Fur scatters the firelight behind it forward round the outline that faces the fire. That rim falls off with the distance from the fire, as its light does, and at night it is most of what shows of a dog.
- The legs step for real. Each paw stays where it was put down until its turn in the gait (walk, trot or gallop) comes round, and swings in time with the gait. The legs reach the paws by two-bone inverse kinematics, softened near full stretch so a knee does not snap straight.
- The head looks where the dog is going, sniffs at the ground and the props with a twitch of the nose, and turns to the other dog. The ears swing with the head and the tail wags with the mood.
- They find a way round the ring of stones, the props and any log lying out of the fire, and round each other.
- The meeting is beside the fire, a little behind it, so the fire lights them. The dog being mounted faces the way with room behind it and a short way round for the other.
- They run off along lanes that stay clear of the props, each on its own lane.
- Each dog casts six shadow capsules, in the fire's light, the sun's and the moon's.
- The dogs have their own random stream. Whether they come or not, the fire and the visitors play out the same for a seed.

## The lakeshore

The ground round the fire, the stones of the ring and the bark of the logs are photo-scanned materials from [Poly Haven](https://polyhaven.com). Each has colour, surface relief (a normal map), roughness and ambient occlusion. All are public domain (CC0) and listed in `assets\LICENSE-room.txt`. `tools\room.py` converts them into `assets\room.pak`:

```
python tools\room.py fetch     downloads the materials into build\polyhaven
python tools\room.py bake      writes assets\room.pak (about 36 MB)
```

It needs Python 3.8 or later with numpy and Pillow, and is only needed to change the textures. The list is `MATERIALS` in `tools\room.py`. The fetch checks Poly Haven's checksums.

The props on the near shore are 3D models, drawn as triangles after the ray-traced scene and lit the same way. `tools\props.py` bakes them into `assets\props.pak`:

```
python tools\props.py fetch    downloads the models into build\polyhaven_models
python tools\props.py bake     writes assets\props.pak (about 33 MB)
```

- **The stump, the fallen trunk, the rocks, the ferns and the dry branches** are photo-scanned CC0 models from Poly Haven, credited in `assets\LICENSE-props.txt`.
- **The spruces** are grown by `props.py` itself (`SPRUCES` sets their seed, height and crown). Each is a tapering trunk with buttress roots, and whorls of drooping branches with photographed sprays of needles along them, cut out of their cards by an alpha mask. The bark and the sprays come from Poly Haven's *Fir Tree 01*, whose own mesh, at 8 million polygons, is far too heavy. The sprays are tinted from a fir's yellow-green to a spruce's darker blue-green.
- **The breeze** sways the trees and the ferns, more the higher up, and makes the sprays flutter.
- **Where each prop stands** is drawn at random for each run by `props_lay_out` in `src\render_props.cpp`, from the run's seed. The big spruces stand down the bank at either side and the young ones nearer in. The trunk and the stump lie across the fire from each other, and the rocks, branches and ferns are scattered about, the ferns mostly at the foot of something. Nothing stands on the visitors' path in front of the fire, in a strip either side of the fire, in the water, or in another prop's way.
- **They are drawn twice**, depth alone and then lit. A crown is many overlapping cards, and each lit pixel runs the scene's ray-traced lighting, so the lit pass shades only the nearest card at each pixel. For that, the depth buffer holds the standard perspective depth of the view distance, which the rasterizer gives the props and the people directly and the ray-traced passes compute.

The bake needs Python 3.8 or later with numpy and Pillow, and the fetch checks Poly Haven's checksums.

The rest is drawn by the shaders:

- **The pit, the shore and the lake** are ray-traced, not drawn from triangles. The ground is solved exactly where it is flat or in the ash bowl, and marched down the bank. Each pixel works out where its neighbours' rays meet the surface and samples with 8x anisotropic filtering, so the ground stays sharp as it recedes.
- **The stones** are distance fields, each a blend of an egg and a rounded block with a facet or two split off, plus scanned relief. The physics uses the same layout, so logs rest against them.
- **The lake** mirrors the far shore and the sky, by the Fresnel term, over its pebble bed in the shallows. Ripples finer than a pixel turn into a rougher glitter of the sun and the moon. Close in, the glitter breaks into glints that twinkle. Its brightness is capped, so a low sun's path does not bloom over a visitor standing in front of it.
- **The far shore** is about 440 m away. It is a bank under a lumpy canopy of birch and alder crowns, with three rows of spruces and the odd pine rising out of it, all as antialiased silhouettes lit by the sky. Behind are forested hills and mountains, hazed by the air.
- **The sky** is computed on the GPU every frame from the positions of the sun and the moon: single scattering in a modelled atmosphere, baked into a table that also gives the scene its sky light. The sun follows a late-summer day at 50° north, and the moon its phase.
- **The night sky** has some 50,000 stars, about 2,000 of them as bright as the stars an eye can see. They are denser along the Milky Way, twinkle and turn with the sky. The night is drawn brighter than an eye beside a fire would see it, as a long exposure shows it.
- **The logs** are ray-traced too. A round is a slightly tapering cylinder. A quarter is a quarter of a round twice as thick, lying on one split face in the space the physics gives the log, so it rests where the physics puts it. The bark is a scanned photo (birch's white paper bark is procedural).
  - A split face shows bare wood, as on real split firewood: the rings run along it in stripes, with darker heartwood, and torn fibres ridge it. A sawn end shows the rings round the pith, drying cracks and the bark in section.
  - As a log burns it scorches, then blackens from underneath and from its ends. The char cracks into blocks, wider cracks running across the grain, and greys with ash where it burns. The cracks glow first, in patches that drift slowly, mostly underneath. A quarter's sharp edges burn round.
- **The flames** are the simulation drawn on a sheet through the middle of the pit. They fade in over a band either side of it, so a log that slants through the sheet passes gradually into the flames instead of showing a hard line where it crosses.
- **Anti-aliasing:** after tone mapping, FXAA smooths the edges of the near things: the ground, the stones, the logs, the props and the visitors. The scene marks them in its alpha, so the stars, the water's glitter and the far shore keep their sharpness. It costs about 0.2 ms a frame at 5120 × 1440.

The lighting is ray-traced in the same shader that traces the scene:

- **Shadows:** the fire's light comes from two grids of lights summed from the simulation, a fine one for the pit itself and a coarse one for everything further away. Each light is a soft disc. Shadow rays find where the ring of stones, the logs and the visitor hide it. So the stones throw long, flickering shadows across the ground, and the inside of the ring lights up.
- **Sun, moon and sky:** the sun and the moon each light the scene through the atmosphere's colour at their height, and the sky's ambient light comes from six directions of the sky table.
  - They go down behind a treeline that runs smoothly all the way round: the far shore ahead, and the forest's edge 180 m behind the camp (`FOREST_BACK`).
  - Their light fades out as they sink into the treetops, over at least 0.7°, and deeper for a fast day, so that it always takes ten seconds or so (`horizon_fade` in `src\world.cpp`).
  - The stones' and logs' shadows pass from the sun's to the moon's as one light takes over from the other.
- **Ambient occlusion:** a distance field of the stones and the logs darkens the bowl, the gaps between the stones and the coals under the logs.
- **The visitor's shadow:** capsules stand in for the body, the limbs and the feet, heel to toe, rolling with the foot. So the shadow joins the feet even in the low light of the fire or an evening sun. Next to the feet the capsules also shade the ground from the sky, a soft contact shadow.
- **The props' shadows:** each prop has a few capsules standing in for it in the ray-traced scene. A spruce's crown is a column of spheres that lets some light through. Shadow rays from the sun, the moon and the fire test them, and they darken the ground under them. So the trees throw long shadows across the shore in the evening, and a log lying by the fire shades the ground behind it.

The visitors are lit with the same lights, and the ring of stones shades their legs from the fire.

## Install as a screensaver

Do one of the following:

- Right-click `Fireplace.scr` (in `build\`, or from a release zip) and choose **Install**. Windows then opens Screen Saver Settings with Fireplace selected.
- Copy `Fireplace.scr` to `C:\Windows\System32`, then choose **Fireplace** in Screen Saver Settings.

**Settings...** in that dialog opens the Fireplace options:

| Setting | Choices |
|---|---|
| Quality | Full resolution, or render the scene at 75 / 60 / 50 % and scale it up |
| Frame rate | 60 fps, 120 fps or the monitor's refresh rate |
| Visitors | About every hour (the default), 30, 15, 5 or 2 minutes |
| A day and a night take | 10 minutes, 30 minutes, 1 hour (the default), 2 hours, or 24 hours with the clock |
| Cheeky gags | The farting and scratching, and the dogs humping. Off leaves the polite gags only, and the dogs play |

The settings are stored in the registry under `HKEY_CURRENT_USER\Software\Fireplace`.

## Keys

In the screensaver:

- The **volume keys** (up, down and mute), including a volume knob, change the volume of whatever is playing and leave the fire running. So do the media keys (play/pause, next, previous).
- Any other key, a mouse click or moving the mouse ends the screensaver, as usual.

In the window version (run `Fireplace.exe`, or `Fireplace.scr /w`):

| Key | Action |
|---|---|
| Space | Call a visitor now |
| D | Call the dogs now (at night only) |
| F11 | Switch between full screen and a window |
| Esc | Quit |

## Developer commands

These run without a window and write files, for checking changes:

```
Fireplace.exe /render out.png 5120 1440 <seconds> [key=value ...]
Fireplace.exe /sheet out.png <tile-w> <tile-h> <start> <step> <cols> <rows> [key=value ...]
Fireplace.exe /bench out.txt 5120 1440 <frames> [key=value ...]
```

- `/render` simulates up to the given time and saves one frame.
- `/sheet` saves a grid of frames: `cols × rows` of them, starting at `start` and `step` seconds apart.
- `/bench` times the given number of frames with a visitor in view.
  - It also reports the slowest of its first frames, while the visitor's model loads in the background.
  - Frame 0 is left out, because the first frame drawn warms up the whole scene.

Useful keys:

- `seed=` and `stage=` set the random seed and how far the fire has burnt (0 to 1). The seed also lays out the props, the far shore and the stars, so `seed=1` (the default) gives the same shore every time.
- `visit=<seconds>` brings a visitor at that time.
- `due=<seconds>` schedules a visit instead, as the screensaver does.
  - The world picks the visitor itself, five seconds early, and preloads their model.
  - With `/bench`, a large value times the fire with no visitor.
- `who=` picks the visitor: hank, dave, lumberjack, grandpa, lady_red, lady_blonde or lady_pj.
- `gag=` picks what they do, and `side=` which side they enter from.
- `tod=<hours>` sets the time of day by the sun (12 is noon; the default is 22). `day=<minutes>` sets how long a day and a night take (default 60).
- `moon=` sets the moon's phase: 0 new, 0.25 first quarter, 0.5 full (the default is 0.38). The waxing moon is in the west in the evening: `tod=20.2 moon=0.17` puts a crescent over the lake.
- `meteor=<seconds>` starts a shooting star at that time.
- `scale=` sets the render scale, like the Quality setting.
- `cheeky=` turns the cheeky gags on or off.
- `view=close` or `view=wide` holds the camera on the fire or on the whole shore. By default it follows the visits.
- `props=0` leaves out the props, to time them.
- `stray=x,z[,yaw]` drops a cold log on the ground there at the start, for the next visitor to fetch (up to three).
- `dogs=<seconds>` calls the dogs at that time, whatever the time of day: `tod=14` shows them in daylight. Otherwise they do not come in these runs.
  - `breeds=a,b` picks them: terrier, dachshund, chihuahua, corgi, pug or beagle.
  - With `/bench`, there is no visitor (one would send them off), and the frames are timed 25 seconds after the dogs are called.

`/bench` also times each part of the frame on the GPU, in a separate run of 120 frames, and prints the split on a second line.

## Performance

Measured at 5120x1440 on an RTX 4070 with nothing else using the GPU (check that no other screensaver or game is running: either makes these numbers several times worse):

| Scene (at night) | Close on the fire | The whole shore |
|---|---|---|
| The fire alone | 5.7 ms | 4.6 ms |
| A visitor in view | 6.1 ms | 4.8 ms |
| A visitor in view, Quality 75 % | 4.0 ms | |

The table was measured before the near-shore props were added, so it is the cost without them (`props=0`). The props add 4 to 7 ms:

| With the props | Close on the fire, at night | The whole shore, at noon |
|---|---|---|
| A frame | 10.8 ms | 11.6 ms |
| The props' own pass | 3.9 ms | 6.0 ms |

The whole shore at noon takes 4.9 ms without the props. The props' own pass is dearest in the wide view, where the spruces' needle cards fill the edges of the screen. The rest of what they add is their shadows in the ray-traced scene. Before the depth pre-pass, the props' pass took 8 to 11 ms.

At the default 60 fps (16.7 ms a frame) the GPU is idle about a third of the time. The ray-traced scene takes 3.5 to 6 ms of a frame and the props 4 to 6 ms. The scene is cheapest in the wide view, where more of the screen is sky. Daytime is about the same as night.

Decoding the textures at start-up takes about 150 ms, and the props' about 250 ms.

The dogs add about 1 ms to a night frame close on the fire: 11.0 ms against 10.0 ms with the props, their own pass 0.6 ms.

Loading a visitor's model takes 90–120 ms on a background thread. In the bench, the slowest frame during a load (about 16 ms, an occasional scheduling hiccup) was no slower than the slowest frame with the model already loaded.

## Not yet verified

- **The volume knob during the real screensaver** has not been checked with music playing. Windows can briefly take focus to show its volume pop-up. The screensaver allows for that for 3 seconds after a volume key and takes the focus back. Whether that holds on your system needs checking with the installed screensaver.

The preview in Screen Saver Settings (`/p`) has been tested with a stand-in parent window. It draws the fire within half a second and exits when the dialog closes.

## Licence

The code is under the MIT licence (see `LICENSE`). The assets in `assets\` keep their own licences, which also cover the copies built into `Fireplace.scr`:

- The visitors are Microsoft Rocketbox avatars, under the MIT licence: `assets\LICENSE-Rocketbox.txt`.
- The models and materials of the scene are from Poly Haven, in the public domain (CC0): `assets\LICENSE-props.txt` and `assets\LICENSE-room.txt`.
