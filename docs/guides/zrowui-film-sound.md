A film can have three kinds of sound: the sounds of the filmed app, sound files, and music that you write as notes. zrowui mixes them into one track.

## The sounds of the app

If the track of your app has `sound` lines, the film plays them. In an app they are very quiet. Beside music set `film.clip_volume` to a value from 4 to 8.

## Files and single sounds

```blood app/guide_examples/film_app/main.blood#sounds
```

The numbers are the second at which it starts, and how loud it is. Use only music that you have a license for.

## Music from notes

A `Tune` needs no license, because you write it yourself:

```blood app/guide_examples/film_app/main.blood#music
```

`126.0f32` is the tempo in beats a minute. A chord starts at a beat and lasts for some beats. In a line each word is a note, `-` is a rest and `_` holds the note before.

To put a strong beat on a cut, work out the tempo as beats × 60 ÷ seconds.

Three parts are enough: something that rises, a groove, and a last chord at the end.

## Listen to it

```sh
target/film --out film.wav
```

This writes only the sound and takes about a second. For a social network the loudness should be between -16 and -14 LUFS. `ffmpeg` measures it:

```sh
ffmpeg -i film.mp4 -af ebur128=peak=true -f null -
```
