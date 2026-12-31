# ARA 2 editors on an audio clip, hosted in the unidaw process

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-23

## Context

ARA 2 lets an audio editor (a VST3 plugin such as Melodyne or Acoustica)
read the audio of a clip directly instead of recording it first. Other DAWs
support it. What is there for unidaw:

- **Tracktion Engine** contains a complete ARA host per audio clip (one ARA
  document per plugin and edit, edits saved in the edit file). It was
  switched off (`TRACKTION_ENABLE_ARA=0`).
- **ARA SDK** 2.3 (`ARA_API`, `ARA_Library`): Apache-2.0, compatible with
  AGPLv3. JUCE and the engine need its headers to build.
- **Plugins on Linux** (as of 2026-12-23): Melodyne has no Linux version,
  and yabridge (Windows plugins on Linux) lists ARA only as a plan in its
  roadmap — so Melodyne cannot be used over ARA in unidaw. Acon Digital
  offers a public Linux beta of Acoustica 8 with an ARA plugin.
- **Sandbox**: unidaw runs VST3 plugins in host processes. ARA hands
  pointers between the host and the plugin's own component; that does not
  work through the proxy of the sandbox.

## Decision

- unidaw is an ARA 2 host. The op `setClipAra {track, name, plugin}` puts an
  editor on one audio clip, `clear: true` removes it with its edits.
- It uses the host of the engine. The ARA SDK headers are part of the source
  tree (`dawd/vendor/ARA_SDK`), so a build needs no extra download.
- The plugin instance of a clip runs **in the unidaw process**, without the
  sandbox. The same plugin used as a module stays in the sandbox.
- The editor window is the existing op `pluginWindow` with the address
  `a<N>` of the clip. Closing it after an edit books one action with undo.
- The editor works on the file as it is: a clip that is warped, stretched,
  reversed or transposed is refused, and these ops refuse a clip with an
  editor.
- If the plugin is missing, render and analysis stop with an error instead
  of leaving out the clip; the edits stay in the song.
- unidaw ships no ARA plugin. For pitch the built-in correction stays.

## Alternatives

- **ARA through the sandbox** (the whole ARA interface over shared memory):
  weeks of work and a second ARA implementation to keep up to date, for few
  plugins on Linux today.
- **Wait until Melodyne works on Linux**: the engine part is ready, and
  other editors already exist.

## Consequences

- A crash of an ARA editor takes unidaw down. The song is saved while the
  window is open (autosave), so the way back is the normal crash recovery.
- The engine gets two small patches
  (`tracktion-ara-instance-in-process.patch`, and
  `tracktion-ara-loop-offset.patch` for loops with an offset).
- Tested with an own test plugin (`plugins/testara`, `ara_clip_flow`). No
  commercial ARA editor has been tried yet.
