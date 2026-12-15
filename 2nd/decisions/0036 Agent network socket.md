# 0036 Agent network socket

- Status: Accepted
- Date: 2026-12-15

## Context

The [[decisions/0019 Agent socket|agent socket]] is a named pipe that only the signed-in user can open, and MCP clients reach it through `canawesome-cli mcp`, a stdio program the client has to start. Friend found an agent slow to get going that way, and asked for a real-time socket with an API or MCP that only allows localhost or whitelisted addresses, set in Preferences under Agents > Network Security, with the CLI and the socket kept in step, and with agents able to see the video frame by frame and hear it.

## Decision

- **One TCP port, several protocols.** With the network socket on (off by default, and only while agents are allowed), the app listens on a port (47800) and tells protocols apart by the first byte: JSON-RPC lines (as on the pipe) or HTTP. HTTP serves MCP's streamable HTTP transport at `POST /mcp` (JSON replies only; no server-sent events, since nothing is pushed yet) and JSON-RPC at `POST /rpc`. No Qt HttpServer module: a small parser in `AgentAccess.cpp` is enough and keeps the dependency list as it is.
- **One MCP implementation.** The MCP layer moves from the CLI into `core::mcp` with an asynchronous transport, so `canawesome-cli mcp` and `/mcp` give the same tools from the same `commands.list`. New capabilities reach both at once.
- **Loopback by default, a list for anything else.** Listening is on 127.0.0.1 and ::1 unless the allowed list names a non-loopback address or subnet; then it listens on every network and drops peers not on the list. Other computers always need a 32-byte random token; loopback needs it only when asked (shared computers). HTTP requests with an `Origin` need the token, and a `Host` that isn't an address or localhost is refused, which stops web pages and DNS rebinding. The pipe keeps its user-only access and needs no token.
- **No TLS.** A self-signed certificate would push every client into turning off verification. The preferences say the connection is plain and to keep other computers to trusted networks; WSL is the main case.
- **Seeing and hearing go through the exporter.** `look.frame`, `look.frames`, `listen.audio` and `look.video` (`AgentMedia`) render with `render::exportTimeline` on one worker thread, so an agent sees exactly what an export would. They are not bus commands (the bus is synchronous and on the GUI thread); `AgentServer` serves them and adds them to `commands.list`. Pictures and sound go inline as base64, which MCP turns into image and audio content.
- **Agents are named in the history.** Each request may carry `agent` (the MCP client's name, or canawesome-cli); undo steps recorded while it runs get `"agent": name` in the project's history log, for the history sidebar's robot mark.

## Alternatives

- **Qt HttpServer or a WebSocket server**: another Qt module to ship for a few hundred lines of parsing; MCP clients speak streamable HTTP, not WebSocket.
- **Network socket for the pipe's protocol only**: still needs a helper for MCP, which was the complaint.
- **Bus commands for frames and sound**: would block the window for each render.

## Consequences

- Antivirus or firewall prompts appear only when another computer is allowed (listening on every network).
- `events.subscribe` from [[decisions/0034 Control surfaces and MIDI|0034]] can add server-sent events on `GET /mcp` later.
