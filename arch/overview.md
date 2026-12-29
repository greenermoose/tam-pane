# How tam-pane works

Start here for the running compositor. [Data structures](data-structures.md)
explains lifetimes and costs. [Native cutover](native-cutover.md) records
the migration. Since 0.8.23 the native server owns the public socket.
The last wlroots dependency left production in 0.8.29.

## Starting and stopping

```mermaid
flowchart TD
    Main["main.c"] --> Init["server.c • initialize state and policy"]
    Init --> Start["Start backend registry"]
    Start --> Listen["Listen on Wayland and IPC sockets"]
    Listen --> Startup["Queue startup hooks"]
    Startup --> Loop["tam_loop dispatch"]
    Loop --> Work["FD watches, timers and deferred jobs"]
    Work --> Loop
    Loop --> Stop["Stop accepting work and detach native scene"]
    Stop --> Finish["Cancel jobs and release clients, outputs and backends"]
```

The server exports `WAYLAND_DISPLAY` before startup hooks can launch
applications. An output can arrive after startup. During shutdown the
`stopping` flag prevents new arrangement work while callbacks tear down
objects. See [session ownership](session-ownership.md) for the boundary
with the login session.

## Who owns what

```mermaid
flowchart TD
    Server["tp_server"] --> Scene["tp_native_scene"]
    Server --> Monitor["tp_monitor"]
    Server --> Client["tp_client"]
    Server --> Copies["Secondary presentations"]
    Scene --> Surface["surface_tree"]
    Scene --> Output["native_output"]
    Output -->|borrows| Monitor
    Surface -->|mapped window| Client
    Client -->|home| Monitor
    Monitor --> Slots["Tag views and layout slots"]
```

The arrows marked with a relationship describe references. A monitor
can disappear while its clients live on. A client can begin as a launch
frame before it has a wire window. A surface can outlive its shell role.
These three lifetimes need separate teardown paths.

## From a Wayland request to visible content

```mermaid
flowchart TD
    Peer["Wayland client"] --> Wire["wire/server.c • decode and dispatch"]
    Wire --> Pending["wire/surface.c • pending state"]
    Pending -->|commit| Current["Current buffer, regions and damage"]
    Current --> Tree["native_surfaces.c • synchronize surface tree"]
    Tree --> Damage["scene_buffer.c • update buffer and damage"]
    Tree --> Sync["native_scene.c • deferred synchronization"]
    Sync --> Membership["native_outputs.c • enter, leave, scale and pacing"]
    Sync --> Focus["native_focus.c • keyboard and pointer targets"]
```

A synchronized subsurface can wait for its parent commit. The scene keeps
below, main and above buffers in protocol order. Membership accounts for
secondary presentations and the cursor. Frame callbacks and presentation
feedback are distinct. See [surfaces](wire-surfaces.md) and [scene](scene.md).

## Input routing

```mermaid
flowchart TD
    Devices["Physical, nested or headless input"] --> Seat["Input devices and keyboard group"]
    Seat --> Keys["Keyboard policy and shortcut inhibition"]
    Seat --> Pointer["Pointer grabs and hit testing"]
    Keys -->|binding| Action["Compiled action or Lua callback"]
    Keys -->|forward| Target["Effective focus under lock and grab policy"]
    Pointer -->|move or resize| Layout["Window geometry and layout"]
    Pointer -->|forward| Target
    Target --> Wire["wire/seat.c and seat_pointer.c"]
    Wire --> Peer["Focused Wayland client"]
```

The focus stack records window history. A popup, layer, locker or input
method can change the recipient of a key without changing that history.
[Seat](wire-output-seat.md), [IME](wire-ime.md) and [lock](wire-lock-idle.md)
describe forwarding and suppression.

## Arrangement and mirrors

```mermaid
flowchart TD
    Change["Map, tag, output or layout change"] --> Dirty["Mark monitors dirty"]
    Dirty --> Flush["Deferred arrange flush"]
    Flush --> View["Choose view and layout slot"]
    View --> Tiles["Synchronize visible tiles"]
    Tiles --> Place["Place in usable area"]
    Place --> Home["Client scene on home monitor"]
    Place --> Copy["presentation.c • secondary copies"]
    Copy --> Mirror["mirror.c • transform into output view"]
```

The lead monitor supplies the layout in mirror mode. Each presentation
maps the lead geometry into its target view. Pointer coordinates map
back before a tiled drag chooses a drop location.

## Drawing and presentation

```mermaid
flowchart TD
    Frame["Monitor frame while session active"] --> Policy["Check lock and visual effects"]
    Policy -->|effects| FX["visuals_frame.c • draw effects"]
    Policy -->|plain| Scene["scene.c • collect visible entries"]
    FX -->|fallback| Scene
    Scene -->|eligible| Direct["Test direct scanout"]
    Scene -->|composite| Paint["scene_paint.c • cull, damage and draw"]
    Direct -->|rejected| Paint
    Direct -->|accepted| Submit["Output transaction"]
    Paint --> Submit
    FX -->|rendered| Submit
    Submit --> KMS["KMS page flip or backend completion"]
    KMS --> Feedback["Presentation feedback and buffer release"]
```

The plain path can bypass the GPU draw pass for an eligible fullscreen
buffer. Rejection releases the attempted scanout reference before fallback.
The effects path keeps popup clipping separate from window clipping.
See [renderer](renderer.md), [regions](region.md) and [capture](wire-capture.md).

## Output changes and recovery

```mermaid
flowchart TD
    Hotplug["Connector change"] --> Scan["Rescan connectors and modes"]
    Pause["Session paused"] --> Quiesce["Stop frame submission"]
    Quiesce --> Resume["Session active again"]
    Resume --> Restore["kms_resume.c • restore device state"]
    Restore -->|retry| Timer["Deferred retry"]
    Timer --> Restore
    Restore -->|ready| Publish["Refresh outputs and schedule drawing"]
    Scan --> Update["Add, update or park monitor state"]
    Update --> Publish
```

`kms_state.c` stages a whole-device transaction. `kms_fb.c` owns framebuffer
imports, `kms_cursor.c` owns cursor plane updates and `kms_resume.c` handles
resume and flip completion. Logical monitor enablement is separate from
power state. See [backend](backend.md) and [output control](wire-output-control.md).

## Commands, reload and notifications

```mermaid
flowchart TD
    Msg["tam-pane msg"] --> Socket["ipc.c • nonblocking socket"]
    Socket --> Query["ipc_queries.c • state snapshots"]
    Socket --> Parse["ipc_parse.c • validate actions"]
    Parse --> Actions["Compositor actions"]
    Actions --> Reload["Deferred reload"]
    Reload --> Stage["Stage Lua configuration, rules, bindings and hooks"]
    Stage -->|success| Live["Activate new configuration"]
    Stage -->|error| Keep["Keep previous configuration"]
    Actions --> Events["events.c • bounded queue"]
    Events --> Hooks["Lua hooks"]
    Events --> Subscribers["IPC subscribers"]
```

`ipc_proto.c` owns formatting and the command-line client. Lua configuration
and monitor rules live in `lua_config.c`, chord parsing in `lua_chord.c`,
dispatcher construction in `lua_dispatch.c` and binding storage in
`lua_bindings.c`. The runtime in `lua.c` owns deadlines and reload.
See the [IPC contract](ipc.md) and [Lua API](lua-api.md).
