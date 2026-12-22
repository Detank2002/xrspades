# Large Maps

Maps of 1024x1024 and 2048x2048 columns.

| ------------: | ------------- |
| Extension ID: | `0x39`        |
| Packet ID:    | `0x79`        |
| Version:      | 1             |
| Type:         | `HAS_PACKETS` |

Draft, written in the style of [aosprotocol](https://github.com/zerospades/aosprotocol)'s
extensions; not registered there. `0x39` is clear of every id registered or
proposed there as of 22 December 2026.

### Sub Packets:

| Sub ID | Name     | Direction        | Size  |
|--------|----------|------------------|-------|
| 0      | Map Size | Server -> Client | 8     |
| 1      | Map Tile | Server -> Client | 5 + n |

## Sending a map

A map of 512x512 is sent as it always was, to every client, with none of these
packets.

For a larger map the server sends, reliably and in this order:

1. Map Size.
2. [Map Start](https://www.piqueserver.org/aosprotocol/protocol075.html#map-start-075),
   which replaces the world as usual.
3. Every tile, each one once, in any order, in Map Tile packets, in place of the [Map Chunks](https://www.piqueserver.org/aosprotocol/protocol075.html#map-chunk).
4. [State Data](https://www.piqueserver.org/aosprotocol/protocol075.html#state-data), which ends the transfer as usual.

A Map Size applies to the next Map Start only. A Map Start with no Map Size
before it is a map of 512x512, sent in Map Chunks.

The tiles together are the map as it was at Map Start. Blocks that change during
the transfer are sent as ordinary packets, in order, and the client applies them
after State Data, as it does with Map Chunks.

The client disconnects if State Data arrives before every tile has, if a tile
arrives twice or lies outside the map, or if a Map Chunk arrives for a large map.

## Sub ID 0: Map Size

| Field Name    | Field Type | Example    | Notes                                                              |
|---------------|------------|------------|--------------------------------------------------------------------|
| Packet ID     | UByte      | `0x79`     | Always `0x79`.                                                     |
| Sub Packet ID | UByte      | `0`        | Always `0` for this sub-packet.                                    |
| Size          | LE UShort  | `2048`     | `1024` or `2048`: both the width and the height.                   |
| Bytes         | LE UInt    | `23933200` | Bytes of Data in all the tiles, for a loading bar. `0` if unknown. |

The depth is always 64. The client disconnects on any other Size. It must not
trust Bytes for anything but the loading bar.

## Sub ID 1: Map Tile

A tile is 64x64 columns. A map of 1024 has 16x16 of them, one of 2048 has 32x32.

A tile is sent in one Map Tile, or in several when its data is long: the client
joins their Data in the order they arrive, and the last one has Last set. A Map
Tile must not be longer than 65535 bytes, header included, as recordings and some
network libraries keep a packet's length in 16 bits. Parts of different tiles may
be mixed.

| Field Name    | Field Type | Example | Notes                                     |
|---------------|------------|---------|-------------------------------------------|
| Packet ID     | UByte      | `0x79`  | Always `0x79`.                            |
| Sub Packet ID | UByte      | `1`     | Always `1` for this sub-packet.           |
| Tile X        | UByte      | `3`     | Its first column's x is `Tile X * 64`.    |
| Tile Y        | UByte      | `0`     | Its first column's y is `Tile Y * 64`.    |
| Last          | UByte      | `1`     | `1` if this ends the tile, `0` if more of it follows. |
| Data          | UByte[]    |         | To the end of the packet. See below.      |

A tile's Data, once joined, is one complete zlib stream, compressed on its own: no tile needs another
to be read. It holds the tile's 4096 columns in the same [span format](https://github.com/zerospades/aosprotocol/blob/main/mapformat.md#column-data) as the map
data of Map Chunk, x first: `(0, 0)`, `(1, 0)` ... `(63, 0)`, `(0, 1)` and so on.

Which blocks are on the surface, and so have a colour, depends on the whole map:
a block at a tile's edge is judged by its neighbours in the next tile too.

A tile inflates to at most 2 MiB, and is no longer than that compressed. The client stops inflating there and
disconnects, as it does if the data ends early or runs on past the last column.

A server can keep each compressed tile and compress again only those that
changed. Keeping the tiles as they were at Map Start until a transfer ends also
gives it the unchanging copy that [Sending a map](#sending-a-map) asks for.

## Negotiation

Unlike other extensions, this one has to be known before the map is sent. While
a large map is loaded, the server holds Map Size and Map Start back from a
joining client, and runs the handshake, the version request and the
[ExtInfo exchange](https://github.com/zerospades/aosprotocol/blob/main/extensions/extension.md#negotiation-flow)
first. A server on a 512x512 map may keep sending it at once.

The exchange covers the connection: it is not run again when the map changes.

A client lists Large Maps only if it can hold a map of 2048x2048.

## Clients without the extension

Such a client cannot play on a large map, and is never sent one. The server
disconnects it with [reason](https://www.piqueserver.org/aosprotocol/protocol075.html#disconnect-reasons) `3` (wrong protocol version):

* when it answers with an ExtInfo that does not list Large Maps;
* when it has not answered within a time the server chooses, such as 10 seconds,
  since older clients never answer;
* when the map changes to a large one.

The server sends no chat to explain it while the client waits for its first map:
many clients take any packet but Map Start there as an error. Before a map change
it may warn those players in chat.

## The rest of the protocol

Everywhere the protocol, or another extension, limits x or y to a map of 512, the
limit is Size instead. Block positions are integers and player and object
positions are floats, so their packets do not change. The edges behave as they do
on a map of 512: whatever stops, or wraps round, at 512 does so at Size.

An extension whose packets cannot carry a position on the map is not used on it.
XRSpades' Compact World Update (version 1) ends just short of 1024: a server
sends World Update instead on a map of 2048.

The squares of the overhead map stay 64x64 blocks, so that a position called out
in chat means the same to everyone. Columns run `A` to `Z`, then `AA` to `AF`;
rows run from `1` to `32`.

## Map files

This is not part of the protocol, but servers will meet both kinds of file.

* A plain file is only columns, as for a map of 512. Its size is found by
  counting them: 1048576 for 1024x1024, 4194304 for 2048x2048.
* A Voxlap file starts with a 108 byte header: the LE UInt `0x09072000`, the
  width and the height as LE UInts, then 96 bytes of camera position and
  direction. The columns follow. The header is never sent to a client.

See [Extensions](https://github.com/zerospades/aosprotocol/blob/main/extensions/extension.md)
for how extensions are negotiated.
