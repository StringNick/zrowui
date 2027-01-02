A film here is a program. It plays your app with made-up data, puts titles and a pointer over it, and writes a video. Nothing is recorded from the screen, so every frame is exact, and you can make the film again after the interface changed.

You need `ffmpeg` on macOS, Linux, or Windows (`roll` runs on native desktop backends: Metal, Vulkan, and Direct3D 12; not WebGL). All 9 stock shaders and `FilmShader.of_shader(...)` shaders bundle SPIR-V (Linux/Android), Metal/metallib (macOS/iOS), HLSL (Windows), and GLSL source (WebGL). Custom text `film_shader` shaders compile at runtime on Metal only.

## What a film is made of

- A **clip** is the filmed app. It is your program, run in a mode that writes frames.
- A **shot** is a part of the film with a name and a length.
- A **scene** is a function that draws the shot at a given second. It returns ordinary views.

## The scene

```blood app/guide_examples/film_app/main.blood#scene
```

This film has two shots. The first is a title. The second shows the window of the app, with a pointer and captions.

## The film

```blood app/guide_examples/film_app/main.blood#film
```

The app has to know the two modes that are used here, `--track` and `--clip`. [Filming the app](/docs/guide/zrowui-film-app/) shows what they write.

The captions come from marks in the track. `track.say("drag", "Drag it in", "Folders open by themselves")` gives the mark `drag` a line and a smaller one below. Without it the film shows the name of the mark.

## Look before you render

```sh
target/film --sheet 16 --draft --out sheet.png
target/film --still 3.5 --out still.png
target/film --draft --out preview.mp4
target/film --out film.mp4
```

The first command puts 16 frames on one picture. Check that first, because it takes seconds and a full render takes minutes.

## Which format

| For | Options |
| --- | --- |
| A social network | `--social --out film.mp4` |
| A web page | `--out film.webm` |
| A chat | `--out film.gif`, a few seconds at most |

## Keep it short

Fifteen to thirty seconds are enough. Show in the first two seconds why somebody should watch. A caption has at most five words and stays for more than a second. Most people watch without sound, so the film has to work silent.

Use made-up data. Names, paths and messages of real people do not belong in a film.
