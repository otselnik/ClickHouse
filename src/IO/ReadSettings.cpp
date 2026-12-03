#include <IO/ReadSettings.h>
#include <IO/QueryReadCancellationException.h>
#include <IO/S3/ReadCancellationScope.h>
#include <Common/ThreadStatus.h>
#include <Interpreters/ProcessList.h>
#include <Common/CurrentThread.h>
#include <Interpreters/Context.h>
#include <Core/Settings.h>

#include <memory>

namespace
{
constexpr size_t METADATA_FILE_BUFFER_SIZE = 32768;
}
namespace DB
{

namespace S3
{
namespace
{
constinit FiberLocal<bool, FiberLocalSlot::S3_READ_CANCELLATION_ENABLED> read_cancellation_enabled;

std::shared_ptr<QueryStatus> getQueryStatus()
{
    auto context = CurrentThread::tryGetQueryContext();
    return context ? context->getProcessListElementSafe() : nullptr;
}

std::shared_ptr<QueryStatus> getCancelledQuery(bool enabled)
{
    if (!enabled || ThreadStatus::QueryCancellationBlocker::isActive())
        return {};

    auto status = getQueryStatus();
    if (status && status->isKilledForStorageRead())
        return status;
    return {};
}
}

ReadCancellationScope::ReadCancellationScope(bool enabled)
    : previous(read_cancellation_enabled)
{
    read_cancellation_enabled = enabled;
}

ReadCancellationScope::~ReadCancellationScope()
{
    read_cancellation_enabled = previous;
}

bool ReadCancellationScope::isEnabled()
{
    return read_cancellation_enabled;
}

bool ReadCancellationScope::isSelect()
{
    const auto status = getQueryStatus();
    return status && status->getQueryKind() == IAST::QueryKind::Select;
}

bool ReadCancellationScope::isCancelled()
{
    return getCancelledQuery(isEnabled()) != nullptr;
}

void ReadCancellationScope::check(bool enabled)
{
    if (auto status = getCancelledQuery(enabled))
    {
        try
        {
            status->throwIfKilled();
        }
        catch (const Exception & e)
        {
            throw QueryReadCancellationException(e);
        }
    }
}
}

ReadSettings getReadSettings()
{
    auto query_context = CurrentThread::tryGetQueryContext();
    if (query_context)
        return query_context->getReadSettings();

    auto global_context = Context::getGlobalContextInstance();
    if (global_context)
        return global_context->getReadSettings();

    return {};
}

ReadSettings getReadSettingsForMetadata()
{
    ReadSettings read_settings = getReadSettings();
    read_settings.local_fs_settings.method = LocalFSReadMethod::read;
    read_settings.remote_fs_settings.method = RemoteFSReadMethod::threadpool;
    read_settings.remote_fs_settings.prefetch = false;
    read_settings.enable_filesystem_cache = false;
    read_settings.read_through_distributed_cache = false;
    read_settings.local_fs_settings.buffer_size = METADATA_FILE_BUFFER_SIZE;
    read_settings.remote_fs_settings.buffer_size = METADATA_FILE_BUFFER_SIZE;

    return read_settings;
}

ReadSettings ReadSettings::adjustBufferSize(size_t file_size) const
{
    ReadSettings res = *this;
    res.local_fs_settings.buffer_size = std::min(std::max(1ul, file_size), local_fs_settings.buffer_size);
    res.remote_fs_settings.buffer_size = std::min(std::max(1ul, file_size), remote_fs_settings.buffer_size);
    /// Note, we do not touch `remote_fs_settings.large_buffer_size` since when
    /// `filesystem_cache_settings.prefer_bigger_buffer_size` is set the buffer
    /// may grow up to `large_buffer_size`, but it will not exceed total file size.
    return res;
}

void ReadSettings::disableCaches()
{
    enable_filesystem_cache = false;
    read_through_distributed_cache = false;
    use_page_cache_for_disks_without_file_cache = false;
    use_page_cache_with_distributed_cache = false;
    use_page_cache_for_local_disks = false;
    use_page_cache_for_object_storage = false;
    page_cache_settings.cache.reset();
    filesystem_cache_settings.enable_log = false;
    enable_filesystem_read_prefetches_log = false;
    /// The mmap cache is keyed by path + offset + length only, so a rewritten file at the same
    /// path and length would be served from the previous mapping.
    local_fs_settings.mmap_threshold = 0;
    local_fs_settings.mmap_cache = nullptr;
}

void ReadSettings::useForSmallRemoteRead(size_t buffer_size)
{
    remote_fs_settings.method = RemoteFSReadMethod::threadpool;
    remote_fs_settings.prefetch = false;
    remote_fs_settings.buffer_size = buffer_size;
}

}
