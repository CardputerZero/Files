#include "models/files_model.hpp"

#include "models/removable_volumes.hpp"

namespace files {

FilesModel::FilesModel(const FilesConfig& config)
    : _browser(config.start_directory, internal::removableVolumes(), !config.explicit_start_directory)
{
}

}  // namespace files
