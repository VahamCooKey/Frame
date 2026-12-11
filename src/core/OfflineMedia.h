#pragma once

#include <QString>

struct mpv_handle;

namespace OfflineMedia {
// Returns an absolute path on known local storage, or an empty string. Reject
// network paths and mounts before querying their files (a stat can do I/O).
QString localPath(const QString &input);

// Private decoders use these before initialization. The main player uses
// file-local options in its on_load hook so normal streaming can be restored.
bool restrictDecoder(mpv_handle *handle, bool fileLocal);
}
