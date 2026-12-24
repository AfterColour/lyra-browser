// Lyra - synchronization: a folder of this computer as the place for the files (see SyncCore.h). The
// program of some cloud carries it to the user's other computers; Lyra talks to nobody itself.
#pragma once

#include "sync/SyncCore.h"

class FolderDrive : public SyncDrive {
public:
    std::string path;                         // UTF-8, without "\" at the end

    // `chosen` itself when it is Lyra's already, otherwise a folder "Lyra" in it. False: nothing can be written there.
    bool Open(const std::string& chosen);

    SyncResult List(std::vector<SyncFile>& files) override;
    SyncResult Read(const SyncFile& file, std::string& data) override;
    SyncResult Write(const std::string& id, const std::string& name, const std::string& data, SyncFile& written) override;
    SyncResult Delete(const std::string& id) override;
};
