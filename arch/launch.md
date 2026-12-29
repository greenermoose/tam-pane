# Programs that are starting (`0.9.30`)

A slow program used to show nothing between the command and its first window.
Now its frame opens at once, where the window will be, and the program paints
over it. Every program that is announced gets a frame. A slow one also gets a
message: "Opening Chromium, usually about 9 seconds".

## The frame

A frame is an ordinary `tp_client` without a window of the program's
(`wire_window` is NULL and `launch` is set). It is placed by the window rules,
tiled, moved, tagged and closed like any window. The program's first window
takes the same client over, so it keeps the frame's place, tags and ID, and it
is told its size before it draws anything.

- A frame never takes the keyboard. The window does when it maps, unless you
  turned to another window meanwhile.
- Closing the frame does not stop the program. Its window opens normally.
- A window that must float (a dialog, a fixed size) floats when it maps.
- `windows` marks a frame with `loading=1`. The `window.open` event comes when
  the program's window maps, not for the frame.

## Who announces a program

Whoever starts it sends `launch` over IPC ([ipc.md](ipc.md)): the dock on the
click, `tam-app`, and `tam-clam` for a typed command. The launch's ID goes to
the program in two environment variables: `TAM_LAUNCH_ID`, and
`XDG_ACTIVATION_TOKEN`, which many programs send back.

A program that nobody announced gets its frame when it connects to `tam-pane`,
if an earlier launch showed that it opens windows.

## Which window belongs to which launch

In this order:

1. The ID in the window's process (`TAM_LAUNCH_ID` in its environment).
2. The announced process, or one that descends from it.
3. The application ID.

A window that matches nothing opens normally. When a program hands the launch
to a copy that is already running, that copy activates a window with the ID:
a new window takes the frame, and an old one gets the keyboard while the frame
closes.

## When a frame closes by itself

- The process ended, and no other process has the launch's ID.
- Whoever announced it says that it could not be started (`launch end`).
- No window came within 60 seconds. The program goes on.

The process is watched through a pidfd, so nothing polls.

## Times

The time from the announcement to the first drawing is appended to
`~/.local/state/tamlinux/launch-times` (`XDG_STATE_HOME` moves it), one line
per launch, separated by tabs:

    MILLISECONDS  NAME  EXECUTABLE  APP_ID  LABEL  UNIX_TIME

The last 10 of each program count, and their median is its usual time. The
file is shortened when `tam-pane` starts. A program that nobody announced is
timed from the start of its process. A headless session writes no times unless
`XDG_STATE_HOME` is set, so tests stay out of the user's own.

The dock writes the names of the installed programs beside it, in `programs`:
NAME, APP_ID and LABEL, from their desktop entries. A sender then needs to give
only the name.

## The message

It shows at once when the usual time is over `launch_message_after_ms`
([lua-api.md](lua-api.md)), or as soon as the present launch has taken that
long. It is drawn once and does not move.

## Checks

`tests/launch.lua` drives a headless `tam-pane` with `tests/launch-client.c`,
which can be slow to start, slow to draw, fork, lose its window, open none, or
pass the launch to a running copy.
