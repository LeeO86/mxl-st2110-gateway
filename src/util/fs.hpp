// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace mxlgw::util
{
    /// Reads a whole file; nullopt if it cannot be opened.
    std::optional<std::string> readFile(std::string const& path);

    /// Largest domain_def.json or flow_def.json that is read: other programs write them.
    constexpr std::size_t maxDefinitionBytes = 64 * 1024;

    /// Like readFile() for a domain_def.json or flow_def.json. Of a file above maxDefinitionBytes only the
    /// start, which is not valid JSON.
    std::optional<std::string> readDefinition(std::string const& path);

    /// Atomic replace: temp file in the same directory, fsync, rename, fsync of the directory.
    /// Throws std::runtime_error on failure. `mode` applies to the new file.
    void atomicWrite(std::string const& path, std::string const& content, unsigned mode = 0644);

    /// Modification time in nanoseconds since the epoch; nullopt if the file does not exist.
    std::optional<std::int64_t> mtimeNs(std::string const& path);

    /// statfs-based filesystem test; same magic numbers MXL's mxlIsTmpFs uses (tmpfs, ramfs).
    struct FsInfo
    {
        bool exists = false;
        std::string typeName; // "tmpfs", "ramfs", "overlay", "ext4", ... or hex magic
        bool tmpfs = false;   // tmpfs or ramfs
        bool overlay = false; // overlayfs / fuse-overlayfs (container root)
        std::uint64_t totalBytes = 0;
        std::uint64_t freeBytes = 0;
        std::uint64_t deviceId = 0;
    };

    /// Inspects the filesystem holding `path`, or its nearest existing ancestor.
    FsInfo inspectFs(std::string const& path);

    /// Device id of "/" (to detect a path living on the container root filesystem).
    std::optional<std::uint64_t> deviceOf(std::string const& path);

    /// Raises the soft limit of open files to the hard limit and returns the limit now in effect. The usual
    /// soft limit of 1024 is reached by about a thousand open HTTP connections; the HTTP server then cannot
    /// accept the health probes any more.
    std::uint64_t raiseOpenFileLimit();
}
