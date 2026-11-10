#include <vkshd/vkshd.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/make.hpp>
#include <algorithm>
#include <format>

namespace vkshd
{
    namespace
    {
        /** A failed vkl::make as this module's Error: the C name comes from the Info's type. */
        template <typename Info>
        auto vulkan_error(vk::Result r) -> Error
        {
            return Error{ .kind = ErrorKind::Vulkan, .message = std::format("{}: {}", vkl::command_of<Info>, vk::to_string(r)) };
        }

        /**
         * Every stage's bindings in one list. Same set + binding in two stages:
         * one entry with both stage bits, as long as type and count agree (they
         * must: it's one descriptor). A name from either stage is kept.
         */
        auto merge(std::span<const Reflection* const> stages) -> Result<std::vector<Binding>>
        {
            std::vector<Binding> merged;
            for (const Reflection* stage : stages)
                for (const Binding& b : stage->bindings)
                {
                    const auto same = std::ranges::find_if(merged, [&b](const Binding& m) { return m.set == b.set && m.binding == b.binding; });
                    if (same == merged.end())
                    {
                        merged.push_back(b);
                        continue;
                    }
                    if (same->type != b.type || same->count != b.count)
                        return std::unexpected{ Error{ .kind    = ErrorKind::WrongType,
                                                       .message = std::format("set {} binding {}: {} in one stage, {} in another", b.set, b.binding,
                                                                              vk::to_string(same->type), vk::to_string(b.type)) } };
                    same->stages |= b.stages;
                    if (same->name.empty()) same->name = b.name;
                    if (same->block.empty()) same->block = b.block;
                }
            std::ranges::sort(merged, {}, [](const Binding& b) { return std::pair{ b.set, b.binding }; });
            return merged;
        }

        /** One range over every stage's push constants: simplest valid layout for a small block. */
        auto merge_push(std::span<const Reflection* const> stages) -> std::optional<PushConstants>
        {
            std::optional<PushConstants> merged;
            for (const Reflection* stage : stages)
            {
                if (!stage->push) continue;
                const PushConstants& p = *stage->push;
                if (!merged)
                {
                    merged = p;
                    continue;
                }
                const std::uint32_t end = std::max(merged->offset + merged->size, p.offset + p.size);
                merged->offset          = std::min(merged->offset, p.offset);
                merged->size            = end - merged->offset;
                merged->stages |= p.stages;
            }
            return merged;
        }
    }

    auto Layout::create(std::span<const Reflection* const> stages, std::string_view name) -> Result<vkl::ref_ptr<Layout>>
    {
        if (!vkl::global::gpu)
            return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = "vkl::global::gpu is not initialized" } };
        const vk::Device device = vkl::global::gpu->device();

        auto bindings = merge(stages);
        if (!bindings) return std::unexpected{ std::move(bindings.error()) };
        const std::optional<PushConstants> push = merge_push(stages);

        // Set indices 0..max all need a layout, even unused ones in the middle
        const std::uint32_t set_count = bindings->empty() ? 0 : bindings->back().set + 1;
        std::vector<vk::UniqueDescriptorSetLayout> owned;   // unique until handed to Layout: an error midway leaks nothing
        for (std::uint32_t set = 0; set < set_count; ++set)
        {
            std::vector<vk::DescriptorSetLayoutBinding> entries;
            for (const Binding& b : *bindings)
                if (b.set == set) entries.emplace_back(b.binding, b.type, b.count, b.stages);
            auto layout = vkl::make(device, vk::DescriptorSetLayoutCreateInfo{}.setBindings(entries), "{} set {}", name, set);
            if (!layout) return std::unexpected{ vulkan_error<vk::DescriptorSetLayoutCreateInfo>(layout.error()) };
            owned.push_back(std::move(*layout));
        }

        std::vector<vk::DescriptorSetLayout> sets;
        for (const auto& layout : owned) sets.push_back(*layout);
        std::vector<vk::PushConstantRange> ranges;
        if (push) ranges.emplace_back(push->stages, push->offset, push->size);
        auto pipeline_layout = vkl::make(device, vk::PipelineLayoutCreateInfo{}.setSetLayouts(sets).setPushConstantRanges(ranges),
                                         "{} layout", name);
        if (!pipeline_layout) return std::unexpected{ vulkan_error<vk::PipelineLayoutCreateInfo>(pipeline_layout.error()) };

        for (auto& layout : owned) static_cast<void>(layout.release());   // Layout owns them now (retired in its destructor)
        return vkl::make_ref<Layout>(Key{}, vkl::global::gpu, std::move(*bindings), push, std::move(sets), pipeline_layout->release());
    }

    Layout::Layout(Key, vkl::ref_ptr<vkl::GpuContext> ctx, std::vector<Binding> bindings, std::optional<PushConstants> push,
                   std::vector<vk::DescriptorSetLayout> sets, vk::PipelineLayout layout) noexcept
        : ctx_{ std::move(ctx) }
        , bindings_{ std::move(bindings) }
        , push_{ push }
        , sets_{ std::move(sets) }
        , layout_{ layout }
    {
    }

    /** Retired, not destroyed: with frames in flight the GPU may still use them. */
    Layout::~Layout()
    {
        ctx_->deletion().retire(layout_);
        for (const vk::DescriptorSetLayout set : sets_) ctx_->deletion().retire(set);
    }

    auto Layout::find(std::string_view name) const noexcept -> const Binding*
    {
        const auto it = std::ranges::find_if(bindings_, [name](const Binding& b) { return b.named(name); });
        return it != bindings_.end() ? &*it : nullptr;
    }
}
