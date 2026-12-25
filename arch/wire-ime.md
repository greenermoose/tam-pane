# Native Wayland text input and input methods

0.8.12 implements text-input-v3 and input-method-v2 on the private
libtam-wire display. Both managers advertise interface version 1, the
version used by the current session. The checked-in XML defines the
protocol. wlroots at `42c5c04d` provided a reference for focus and
activation events, popup roles, keyboard grabs, and inert resources.
The compositor connects these handlers on its private display in
0.8.22. The roadmap schedules the public display switch for 0.8.23.

## Focus and edits

The native seat drives focus. Every text-input object on the focused
client receives enter, even if an input method has yet to connect.
Each connection owns its list, so focus changes visit only the old and
new clients. An enabled object represents one editing context. A
committed enable starts a fresh context, including when two fields in
one surface use the same object. Focus loss clears that context and
discards pending state.

Requests double-buffer the editor state. A validated surrounding string
moves from pending to current at commit. Commits with unchanged
surrounding text reuse its storage. Byte offsets must be on UTF-8
boundaries. Malformed field updates leave previously accepted fields
intact. The IME receives activation, initial context, and done as one
transaction. The application receives edits followed by done carrying
its own request count.

IME commit counts and application commit counts are independent. Older
acknowledgments from the current activation still deliver edits, in
accord with the XML. wlroots drops those edits. The native server keeps
the first done count of the current activation and rejects serials
outside that interval, using a half-range window across wire counter
wrap. This prevents a delayed edit from reaching a different field.
No history of surrounding text is needed for this check.

## Access, grab, and popup ownership

Applications can bind text input, including through a security context.
Input methods follow the existing direct same-UID registry policy.
One method owns the seat. A duplicate gets unavailable and remains
inert. Releasing the grab or losing either client clears the relevant
resources. Lock clears the editor context and suspends the grab until
unlock. The seat synthesizes releases only for presses already sent
to a suspended grab.

The seat reuses its sealed keymap descriptor and repeat settings. A
key press belongs to the ordinary keyboard path or to the active grab.
Grabbed keys stay out of ordinary keyboard enter arrays and activation
serials. Releases for a retired grab are swallowed. The host handles
compositor shortcuts and chooses which physical input to send to the
seat before this routing. During the parallel-display stage, the host
suspends native grab routing while the public seat has keyboard focus or
the session is locked.

The host enables the module with `tp_wire_ime_enable` and supplies the
focused surface origin and current output bounds through
`tp_wire_ime_geometry`. Pass updated geometry when the focus surface
moves or its output bounds change. The placement callback gives a
layout box or withdraws the popup with NULL. The host places it above
normal content and handles ordinary surface damage and frame callbacks.
Use the seat's effective focus throughout, including layer surfaces
and subsurfaces. Callbacks run on the display thread and must defer
dispatch and destruction until return.

The popup uses a permanent surface role. It shows only while there
is a buffered popup, an active context, and placement bounds. Cursor
geometry falls back to the focused surface origin. Placement flips and
slides at output edges and caches the last rectangle and layout box.
The protocol object can outlive an input method or disconnected surface
as an inert destructor target. Either teardown order removes the scene
placement while the surface is valid.

## Returning unconsumed keys

Develop work, 2026-12-19.

A focused editor enables text-input-v3. The active input method can
take a keyboard grab, commit composed text over input-method-v2 and
return unconsumed keys over virtual-keyboard-v1. Fcitx5 needs both
manager globals before starting its v2 frontend.

Only the current input method holding the active grab can return events
to the unlocked, enabled editor. Use the seat's existing keymap. Keep
returned keys out of shortcut processing and the grab to avoid a loop.
Record their serials like any other key: the editor needs them to set
the clipboard or open a popup (B54).
Do not transfer held keys or stale text to the next editor.

The compositor owns routing, focus, lock boundaries and popup placement.
A Compose sequence belongs to the input method or application handling
that editor. Putting dictionary lookup or Compose policy in the
compositor would couple every client to a single engine. The proposed
shared matcher belongs in libtam-keymap.

## Accented letters from the chord composer

Since 0.8.45. Tap each key in turn:

    Caps Lock, ', e               é
    Caps Lock, /, s               ß
    Caps Lock, /, Shift, s        ẞ
    Caps Lock, Shift, ', u        ü
    Caps Lock, Shift, ', Shift, u Ü

The first key after Caps Lock is a mark: any key that types a character
other than a letter. A letter there still means regular Caps Lock. Shift
before the mark belongs to the mark, and Shift after it belongs to the
next key. Caps Lock again still sends the mark as a chord. Menu search
on text that follows a mark now needs Down first.

On the second key the composer closes and the compositor types Compose,
the mark and that key. It has no rule table, so the boundary above holds:
the input method or the application decides what the keys make. A longer
sequence, such as Compose, ', ^, e for ế, continues with normal typing.

This needs a Compose key in the keymap. `kb_options = "compose:menu"` is
enough, even on a keyboard without a Menu key, and it leaves Right Alt
free as AltGr. Without a Compose key the composer works as before.
`compose:caps` takes Caps Lock away from the composer.

The wire IME test can launch tam-twig's `tam-input` over a private
socket by setting `TAM_TEST_INPUT` to the executable. Its Compose check
expects exactly one é. Also run the regular test without that variable
for lock, role and keyboard grab coverage.

With the same variable, `make test-input` types these sequences with the
chord composer through that executable (`--native-compose`). It needs the
rules in libtam 0.31.2.

## Direct macro insertion

Since 0.9.0 (KB04, D329). `tp_wire_ime_insert` delivers up to 40,000 bytes
of valid UTF-8 directly to the enabled `zwp_text_input_v3` object without
touching the clipboard or reading typed text.

Before sending the first piece it checks, in order:

- session lock (`locked`),
- valid UTF-8 within `TP_WIRE_IME_INSERT_MAX` (`invalid`),
- expected focus surface match (`focus-changed`),
- a focused surface (`no-focus`),
- an enabled text input on the focused client (`no-editor`),
- `password`/`pin` content purpose or `hidden_text`/`sensitive_data` hint
  (`sensitive`),
- an active or pending IME preedit (`composing`), and
- `terminal` content purpose when the text contains `\n` or `\r`
  (`terminal-multiline`), except when the caller allows terminal multiline
  delivery for a terminal known to handle multiline commits as paste
  (`tam-last`, KB05).

Every refusal sends nothing. When all checks pass, the text is split at
UTF-8 codepoint boundaries into pieces of at most 4,000 bytes, each emitted
as `commit_string` followed by `done` carrying the client's commit count.
Because `ime->enabled` is tracked independently of `ime->method`, direct
insertion works with `tam-input`, with another input method, and with none.

Interactive keyboard and composer triggers route through
`tp_actions_run_interactive()` (`src/bindings.c`). On `terminal-multiline`
(an unknown terminal) or `no-editor` (an unlocked, valid-text request on a
focused window without an enabled `zwp_text_input_v3`), it falls back to a
compositor-owned clipboard selection (`tp_wire_data_set_clipboard_text`),
re-checks lock and focus, sends `Ctrl+Shift+v` (terminals) or `Ctrl+v`, and
emits a visible notice that the clipboard was replaced. Every other refusal
(`sensitive`, `locked`, `composing`, `focus-changed`, `no-focus`, `invalid`)
never touches the clipboard and emits a visible explanation without exposing
the macro text.
