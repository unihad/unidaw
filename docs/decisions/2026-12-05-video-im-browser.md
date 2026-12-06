# Video in the timeline: the browser plays the picture, unidaw stores file and offset

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-05

## Context

Music for picture (film, games, ads) needs the video next to the song:
the picture must run with the playhead frame by frame, and the music is
lined up against it. The Tracktion Engine has no video. A decoder in
unidaw (FFmpeg libraries linked in, or GStreamer) would bring codec
licenses (H.264/H.265 patents, LGPL/GPL parts) into the AGPLv3 product and
tens of MB into the AppImage. The Flow UI already runs in a browser, and
every browser decodes video (WebM VP8/VP9/AV1 everywhere, MP4/H.264 where
the browser ships it).

## Decision

- **No video decoder in unidaw.** The Flow UI plays the file in a muted
  `<video>` element in the side panel and follows the playhead: stopped =
  seek to the middle of the frame under the playhead; playing = play with
  a small rate correction, a jump (seek, loop) seeks. unidaw serves the
  file at `GET /video?path=…` with byte ranges (206, at most 8 MB per
  answer), so the browser can seek without loading the whole file.
- **The project stores where the video is and where it starts**:
  `setVideo {file, offset}` keeps the file path (not copied; the UI
  uploads into `media/` like a reference) and the song time of frame 0 as
  a child of the edit (like the markers). `offset` may be negative (the
  video starts before the song). So undo, branches, treeOpen and the node
  files carry it; a partial `bounceNode` shifts the offset with the
  section. `state.video` reports file, offset and — from `ffprobe` —
  fps, size, length and whether the video has sound.
- **ffmpeg of the system is optional** and called as a process, never
  bundled: `ffprobe` reads the frame rate (without it the UI takes length
  and size from the browser), `addVideoAudio` takes the sound of the video
  onto a new audio track at the offset (`media/<video>-audio.wav`, a
  negative offset cuts the start), and `setVideo {testPattern}` builds a
  sync test video (frame number as text and as 12 bit blocks, a white
  flash with a 1 kHz beep on every full second). Without ffmpeg these two
  answer with an error that names ffmpeg.
- **The sound of the video plays through the track**, never through the
  browser, so it is mixed, rendered and in time like any clip.
- **Video export stays outside unidaw**: render the mix and put it
  under the picture with a video tool.

## Consequences

- Which files play depends on the browser: WebM always; MP4/H.264 only in
  browsers that ship the codec (Chromium builds without proprietary
  codecs do not).
- Moving the video does not move a clip that `addVideoAudio` made
  before; take the sound again after moving the video, or move the clip.
- The UI upload holds the file in memory once; very large videos are
  better attached by path through the API (`setVideo {file}`).
- One video per project; several videos (cuts, versions) are open.
