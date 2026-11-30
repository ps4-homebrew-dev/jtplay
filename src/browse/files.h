// SPDX-License-Identifier: GPL-3.0-or-later
//
// What sources made of files and folders share: local drives (fs_source)
// and SMB shares (smb_source).
#ifndef BROWSE_FILES_H
#define BROWSE_FILES_H

#include <string>

#include "browse/source.h"

namespace browse {

// The type of a file by its extension ("clip.MKV" is a video). False for
// a file the browser does not list.
bool ClassifyFileName(const std::string& name, Entry::Type& type);

// "cover.jpg", "folder.png" and the like: a folder's artwork.
bool IsCoverName(const std::string& name);

// Whether a path has "." or ".." among its parts. Ids are checked for it:
// ".." would climb out of a source's root past a check by prefix.
bool HasDotSegment(const std::string& path);

// A folder's listing: its folders, then its files, each by name. Audio
// files without artwork of their own get 'cover' ("" for none).
Listing FolderListing(Listing folders, Listing files, const std::string& cover);

} // namespace browse

#endif
