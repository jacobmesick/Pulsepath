# libcdr, a part of it

This is the part of [libcdr 0.1.7](https://wiki.documentfoundation.org/DLP/Libraries/libcdr) that reads
CorelDRAW files, under the Mozilla Public License 2.0 (`COPYING.MPL`). PulsePath changed it so that it needs
no other library:

- `librevenge/` and `librevenge-stream/` are small stand-ins written for PulsePath, not the library of that name.
- `CDRInternalStream.cpp` unpacks with PulsePath's own code instead of zlib.
- `CDRCollector.*` converts colors with PulsePath's own code instead of Little CMS.
- `CDRParser.cpp` reads style text with nlohmann/json and plain code instead of Boost.
- `libcdr_utils.cpp` keeps text as it is stored instead of converting it with ICU.
- `CDRParser.cpp` also tells which object is a PowerClip and what is in it, and which objects have a mesh fill, and reads spot colors
  from version 13 on by their other values.
- Text isn't read at all.
- Limits keep damaged files from using up all memory.

The rest of libcdr, such as the CMX reader and the drawing output, isn't here. What takes its place is
`src/import/cdr_import.cpp`.
