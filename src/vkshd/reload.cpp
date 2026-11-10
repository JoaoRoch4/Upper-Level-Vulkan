#include <vkshd/vkshd.hpp>
#include <vkl/profile.hpp>
#include <algorithm>
#include <format>

namespace vkshd
{
    namespace
    {
        /** Everything that can reload. Observed, not owned: each one leaves in its destructor. */
        struct Registry
        {
            vkl::Mutex                        mutex;
            std::vector<detail::Reloadable*>  live VKL_GUARDED_BY(mutex);
        };

        auto registry() -> Registry&
        {
            static Registry r;   // function static: every pipeline dies before main returns
            return r;
        }
    }

    namespace detail
    {
        void register_reloadable(Reloadable* item)
        {
            const vkl::Lock lock{ registry().mutex };
            registry().live.push_back(item);
        }

        void unregister_reloadable(Reloadable* item)
        {
            const vkl::Lock lock{ registry().mutex };
            std::erase(registry().live, item);
        }
    }

    /**
     * Under the registry lock: an item being destroyed on another thread
     * waits in unregister until its reload here is over, so it never
     * disappears mid-call.
     */
    auto reload_all() -> ReloadReport
    {
        const vkl::profile::Zone zone{ "hot reload" };
        ReloadReport report;
        const vkl::Lock lock{ registry().mutex };
        for (detail::Reloadable* item : registry().live)
        {
            auto reloaded = item->reload();
            if (!reloaded)
            {
                Error error   = std::move(reloaded.error());
                error.message = std::format("{}: {}", item->label(), error.message);   // which pipeline it was
                report.errors.push_back(std::move(error));
            }
            else if (*reloaded) ++report.reloaded;
        }
        return report;
    }
}
