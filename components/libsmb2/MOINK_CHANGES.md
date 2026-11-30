# Vendored source

Upstream: https://github.com/sahlberg/libsmb2, tag libsmb2-6.2.
Licence: LGPL-2.1-or-later; upstream COPYING and licence files are retained.

MoInk modifications:

- ESP-IDF CMake source list adapted from nopnop2002/esp-idf-smb-client.
- Explicit lwIP dependency and nonfatal warnings for this third-party component.
- Added moink_smb_visit() in lib/libsmb2.c. The single native slideshow task
  consumes directory records as they arrive and frees each record immediately.
  Passing NULL keeps the upstream directory-list behaviour. It is not a general
  multi-context visitor API.
- No SMB writes are used by the MoInk application.
