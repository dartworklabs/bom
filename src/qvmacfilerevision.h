#ifndef QVMACFILEREVISION_H
#define QVMACFILEREVISION_H

#include <string>
#include <sys/stat.h>

inline std::string macFileRevision(const char *path)
{
    struct stat info;
    if (::stat(path, &info) != 0)
        return {};

    // Editors may replace the inode or rewrite it in place and restore its mtime.
    return std::to_string(info.st_dev) + ":" + std::to_string(info.st_ino) + ":"
            + std::to_string(info.st_size) + ":" + std::to_string(info.st_mtimespec.tv_sec) + ":"
            + std::to_string(info.st_mtimespec.tv_nsec) + ":"
            + std::to_string(info.st_ctimespec.tv_sec) + ":"
            + std::to_string(info.st_ctimespec.tv_nsec);
}

#endif // QVMACFILEREVISION_H
