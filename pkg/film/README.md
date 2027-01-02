# zrowui_film

Films written in Blood: promo clips, release videos, animated pictures for a page. The application plays its own scenario without a window
and its frames become a picture in another scene. Everything around it (text, shaders, transitions, camera, key caps, the pointer) is an
ordinary `zrowui_ui` view, drawn as a function of the second. No window opens and nothing runs in real time: every frame is exact and the
same each time.

`ffmpeg` in `PATH` is needed. `roll` runs on native desktop backends (macOS Metal, Linux Vulkan, Windows Direct3D 12; not WebGL). All 9 stock shaders bundle SPIR-V (Linux/Android), Metal/metallib (macOS/iOS), HLSL (Windows), and GLSL source (WebGL). Custom text `film_shader` bodies compile at runtime on Metal in `roll` (and WebGL 2 outside `roll`).

## A film

```blood
fn scene(e: MyLook, film: Film, f: Frame) -> View<FilmMsg> {
    match f.name {
        "title" => title_view(f, "Too many agents?", e.big, "", e.small, 0.1f32),
        _ => box_view(whole, [
            ground_view(f, "film-silk", e.ground),
            window_view(seen, f.picture, 1.0f32),
            pointer_view(seen, f, track, PointerLook.arrow(1.25f32)),
            caption_view(f, track, 900.0f32, e.line, e.note),
            keys_view(f, track, 1500.0f32, 930.0f32, 62.0f32),
        ]),
    }
}

let film = Film.new(1920u32, 1080u32)
film.shots = [
    Shot.new("title", 1.9f32, Enter.cut()),
    Shot.new("window", 20.0f32, Enter.tiles(0.9f32, 0.5f32, 0.5f32, warm)).showing("app", 0.7f32),
]
film.clips = [Clip.of_program("app", "target/my-app", args, o.scale, move track)]
let report = roll<MyLook>(film, look, scene, FilmOptions.parse(std.os.args().view_of())?)?
```

- `Frame` says where the film is: `name` of the shot, `t` its second, `film_t` the second of the film, `clip_t` the second of the clip,
  `picture` its current frame for `image_view`.
- A shot that enters with a transition overlaps the end of the one before it.
- Transitions: `cut`, `fade`, `slide`, `zoom`, `dissolve`, `iris`, `ripple`, `tiles`, and `Enter.own(name, seconds)` for a shader of the film.
- Grounds: `film-silk`, `film-dots`, or a shader of the film.

## The filmed application

`Clip.of_program` starts a program that writes raw RGBA frames to its stdout. What happens in them comes beside, as a `Track`: lines of
`frame, kind, text, note` with tabs between them (`read_track` runs the program that prints them).

| kind | text | note |
|---|---|---|
| `size` | `1440 810`, the window in points | frames a second |
| `pointer` | `x y` | `down` while it is pressed |
| `caption` | a line, or a mark that `Track.say(mark, line, note)` puts words to | the smaller line |
| `key` | `cmd+z`, `cmd+click` | |
| `sound` | name of a sound of `zrowui_feel` | `recording gain side` |
| `box` | id of an element | its `x y w h` |
| `end` | | |

`time_of("mark", "drag")` gives the second something begins, so a camera (`CameraMove`, `camera_at`, `Window.seen`) follows the scenario
when its timing changes. `Clip.of_video` takes a file instead.

## The pointer

`PointerLook.arrow(size)` and its fields: the press (`Ring`, `Spot`, `None`; colour, reach, seconds), its size while pressed, a disc that stays during a drag
(`hold`), a trail, a rest after which it goes away (`idle`), or a picture of the film in place of the arrow.

## A phone

`phone_view(screen, picture, PhoneLook.graphite())` puts the clip on the screen of a phone: metal edge, black frame, keys on the sides and
a soft shadow, corners around the same middles. `screen` is `Window.phone(canvas w, canvas h, w, h, radius)`, the radius that of the
application's `Screen.corner`; `PhoneLook.reach` says how much room the body takes around it. The island, status bar and keyboard are
drawn by `zrowui_ui.PhoneStage` into the clip itself. `finger_view(screen, f, track, FingerLook.soft())` marks the finger from the rows
`pointer` of the track: it presses in, follows and fades. Use it with `PhoneChrome.finger` off, or the clip has a second mark.

A screen drawn 1:1 is the sharpest: a canvas of 540 by 960 at scale 2 takes a phone of 402 by 874 and a clip at `--scale 2`.

## Sound

`film.clip_volume` is for the sounds of the filmed application, `film.sounds` for what the film puts in: `SoundAt.cue`, `SoundAt.file`, `SoundAt.music`.
A `Tune` is music written as notes for eight instruments. All is mixed into one stereo track; a peak that is too high lowers the whole.

## A shader

Only the body is written, `film_shader(helpers, body)` puts the interface around it (`shaders.blood` lists the names):

```blood
film.shaders.push(FilmShader { name: "curtain", glsl: film_shader("", "return uv.x < progress ? TO(uv) : FROM(uv);") })
```

For shaders that run on Vulkan and Direct3D 12 as well, compile a `.glsl` file with `zrowui shaders` and pass `FilmShader.of_shader(my_shader())`.

One that does not compile stops the film with what the compiler said.

## Options

| | |
|---|---|
| `--out FILE` | mp4, mov, webm, webp, gif, or wav for the sound alone; several times for several files from one pass |
| `--draft` | a pixel for a point, 30 frames a second |
| `--still S`, `--sheet N` | one frame, or N of them on one png: the way to look at a film while writing it |
| `--from S --to S` | a part |
| `--social` | drawn at the full scale, written at most 1920 wide, H.264 High with `yuv420p` |
| `--scale N --fps N` | 2 and 60 when not given |

webm is VP9. An animated webp is for short loops and small sizes; a long film is better in webm.
