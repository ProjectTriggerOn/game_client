#pragma once
#include <Ultralight/platform/FileSystem.h>
#include <string>

namespace UI {

// Loads UI assets from the given root directory:
//   Debug:   <exe_dir>/../../ui_src   (sources read in place, so hot reload sees edits)
//   Release: <exe_dir>/resource/ui    (post-build mirror)
class UIFileSystem : public ultralight::FileSystem {
public:
    explicit UIFileSystem(const std::string& root);
    ~UIFileSystem() override = default;

    bool                FileExists(const ultralight::String& path) override;
    ultralight::String  GetFileMimeType(const ultralight::String& path) override;
    ultralight::String  GetFileCharset(const ultralight::String& path) override;
    ultralight::RefPtr<ultralight::Buffer> OpenFile(const ultralight::String& path) override;

private:
    // "index.html" or "/pages/title.html" → absolute path; absolute input passes through.
    std::string Resolve(const ultralight::String& path) const;

    std::string m_root;  // normalized, no trailing separator
};

}  // namespace UI
