# JUCE WASAPI: uninitialized audio session GUID

A minimal reproduction of a JUCE bug on Windows: the standard
shared-mode WASAPI path passes an **uninitialized stack GUID** as the
`AudioSessionGuid` to `IAudioClient::Initialize`, so every JUCE output
stream joins an audio session named by stack garbage instead of the
endpoint's default session. Audio sessions are what the Windows Volume
Mixer shows one row per, and what Windows keys persisted per-app volume
to, so the garbage is user-visible: the application collects extra
mixer rows as it moves between code paths that leave different bytes on
the stack, and a volume the user sets on one of them does not govern
the next.

## The code

`modules/juce_audio_devices/native/juce_WASAPI_windows.cpp`,
`WASAPIDeviceBase::initialiseStandardClient` (line 888 in JUCE 9.0.1,
unchanged on `develop` as of 2026-08-27):

```cpp
GUID session;
auto hr = client->Initialize (isExclusiveMode (deviceMode) ? AUDCLNT_SHAREMODE_EXCLUSIVE
                                                           : AUDCLNT_SHAREMODE_SHARED,
                              getStreamFlags(),
                              defaultPeriod,
                              isExclusiveMode (deviceMode) ? defaultPeriod : 0,
                              (WAVEFORMATEX*) &format,
                              &session);
```

`AudioSessionGuid` is an input-only parameter (`LPCGUID`), and `session`
is never written before the call. The low-latency path directly above
(`initialiseLowLatencyClient`) passes `nullptr`, which joins the
endpoint's default session — the correct behavior.

## What the program shows

`main.cpp` opens the default output through `juce::AudioDeviceManager`,
reopens it, switches between output devices when the machine has more
than one, and switches between the standard and low-latency device
types. After each step it enumerates this process's audio sessions on
every render endpoint via `IAudioSessionManager2` and prints each
session's instance identifier — which embeds the session GUID — and its
state.

Observed on Windows 11 (`OBSERVED_OUTPUT.txt`, single output device):

1. The standard-mode stream's session GUID is
   `{00200016-0003-0000-0300-000000001000}` — not `GUID_NULL`, and not
   a GUID anything chose. Decoded as bytes it is a stale fragment of
   the `WAVEFORMATEXTENSIBLE` staged earlier in the same open:
   `cbSize` 22, `wValidBitsPerSample` 32, `dwChannelMask` 3 (stereo),
   then the first eight bytes of `KSDATAFORMAT_SUBTYPE_IEEE_FLOAT`.
   The "session identity" is leftover format data.
2. Because the leftovers are deterministic for one configuration and
   call path, reopening the same device repeats the same garbage GUID
   and reuses one session — the bug hides in a tight loop.
3. Two paths whose leftovers differ split the same application across
   sessions. Switching the device type to low-latency and back leaves
   the process with **two** sessions on one endpoint — the low-latency
   stream in `{00000000-…}` (the default session) and the standard
   stream in the garbage one — where a correct implementation has one.
   Both rows outlive the streams (state `inactive` after the device
   closes). This matches a long-standing user report:
   <https://forum.juce.com/t/setcurrentaudiodevicetype-creates-multiple-instances-of-standalone-app-within-windows-mixer-console/31282>

Control experiment: with line 888's `&session` replaced by `nullptr`
and nothing else changed, every phase of this program — standard,
reopens, low-latency and back — shares the single default session
`{00000000-0000-0000-0000-000000000000}`, one row total.

## Building

```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
build\SessionRepro_artefacts\Release\SessionRepro.exe
```

(`build.cmd` runs those steps in a VS x64 developer environment. CMake
fetches JUCE 9.0.1.)
