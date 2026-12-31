#include "models/files_model.hpp"

#include "models/removable_volumes.hpp"

namespace files {

FilesModel::FilesModel(const FilesConfig& config) : _browser(config, internal::removableVolumes())
{
}

}  // namespace files
