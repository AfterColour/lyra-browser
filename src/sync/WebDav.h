// Lyra - synchronization: a server of the user's choice as the place for the files (see SyncCore.h),
// spoken to with WebDAV: Nextcloud, ownCloud and many others. Lyra keeps to a folder "Lyra" there and
// touches nothing else in it but files with names of its own.
// Only https; with LYRA_SYNC_SERVER (tests/sync/drive.py) also that address on this computer.
#pragma once

#include "sync/SyncCore.h"

class WebDavDrive : public SyncDrive {
public:
    std::string url;                          // where the folder "Lyra" is; ends with "/"
    std::string user, password;               // an app password, kept with the key of the synchronization

    enum class Trouble { None, BadAddress, NotSecure, NoServer, Untrusted, NotWebDav, WrongPassword, NoFolder };
    // Looks for the files behind what the user has typed (for Nextcloud the plain address is enough) and
    // makes the folder. The members are set when it went well.
    Trouble Connect(const std::string& address, const std::string& newUser, const std::string& newPassword);
    std::string Host() const;                 // to show

    SyncResult List(std::vector<SyncFile>& files) override;
    SyncResult Read(const SyncFile& file, std::string& data) override;
    SyncResult Write(const std::string& id, const std::string& name, const std::string& data, SyncFile& written) override;
    SyncResult Delete(const std::string& id) override;

private:
    int Send(const char* method, const std::string& path, const std::string& headers, const std::string& body, std::string& answer, bool* untrusted = nullptr) const;
    SyncResult Ask(const char* method, const std::string& path, const std::string& headers, const std::string& body, std::string& answer, int& status);
};

// The files in an answer to PROPFIND, without the folders. For tests/sync too.
std::vector<SyncFile> WebDavFiles(const std::string& xml);
