# Real reconstructed Server slice: receive-packet extraction

`nage9_server_framing.c/.h` implement the extraction loop in INetwork.dll's native function at VA `0x60001495`, whose 152-byte x86 body ends at `0x6000152C` and has no calls to OS/game/allocator code. This is substantive recovered packet-framing logic, not an empty game-engine stub.

The public names, C structs and status returns are a **new standalone Lab API**. This is not an ABI-compatible replacement for the original INetwork.dll, COM class, process, or game server. The original method takes ECX=`this`, receives five stack arguments and returns with `RET 0x14`. Its receive-buffer state layout and 32-bit pointers have deliberately not been exposed as a portable C binary layout.

## Supported behavior

- Each packet begins with an unaligned little-endian uint16 payload length, followed by that many payload bytes.
- Only complete packets are returned, up to the caller's output capacity.
- Views refer to the caller's original buffer; no input bytes are copied or changed.
- Payload totals, packet counts and consumed bytes match the original loop for valid bounded inputs.
- The original `buffered > 2` condition is preserved. A zero-payload header by itself waits for another byte. This is a compatibility quirk, not an assumed protocol fix.
- The new API reports invalid pointer/length combinations. Those explicit error returns are wrapper behavior, not recovered original behavior.

`NAGE9_SERVER_BUILD` enables Windows DLL exports. `NAGE9_SERVER_STATIC` permits static linking. The exported calling convention is explicitly `__cdecl`; the build should use a DEF file if undecorated Win32 export names are required.

Before this can be integrated into a replacement network module, its caller must implement the original receive accounting, memory ownership, queueing, asynchronous completion, socket lifecycle, synchronization and COM contracts. Full Map/System reconstruction additionally requires correct class layouts, packet schemas, database contracts, global initialization, compiler/runtime behavior and unresolved large handlers. This slice makes no claim to rebuild the entire Server.

The accompanying vector JSON is generated against the original compiled method using isolated x86 emulation with synthetic buffers. It does not load the DLL or execute Win32/socket/SQL APIs.
