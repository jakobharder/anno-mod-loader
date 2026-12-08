#pragma once
// Protocol v1: each request is a uint32 little-endian JSON byte length followed
// by UTF-8 JSON {id, method, path?}. Responses use the same header framing, then
// byteLength raw payload bytes. Headers are limited to 64 KiB, payloads to 128 MiB.
// hello negotiates the version; read returns bytes or a structured error.
// Requests execute serially against one source; stdin EOF ends the session.
int serveCommand(int argc, const char** argv);
