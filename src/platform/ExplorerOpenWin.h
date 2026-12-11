#pragma once

#include <string>
#include <vector>

// Windows activates Frame's per-user shell verb with -Embedding and supplies
// the full selection as an IDataObject.
std::vector<std::wstring> explorerOpenSelection();
