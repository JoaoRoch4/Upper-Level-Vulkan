#include <vkshd/vkshd.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <algorithm>
#include <format>

namespace vkshd
{
    namespace
    {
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

    namespace
    {
        /** The set to push: the first that is small enough, where there is Vulkan 1.4. */
        auto set_to_push(std::span<const Binding> bindings, vke::Api api) -> std::optional<std::uint32_t>
        {
            if (api < vke::Api::v1_4) return std::nullopt;
            for (auto from = bindings.begin(); from != bindings.end();)
            {
                const auto    end   = std::find_if(from, bindings.end(), [set = from->set](const Binding& b) { return b.set != set; });
                std::uint32_t count = 0;
                for (const Binding& b : std::span{ from, end }) count += b.count;
                if (count <= SetPlan::max_pushed) return from->set;
                from = end;
            }
            return std::nullopt;
        }

        auto plan_sets(std::span<const Binding> bindings, std::span<const vk::DescriptorSetLayout> layouts, std::optional<std::uint32_t> pushed) -> SetPlan
        {
            SetPlan plan{ .pushed = pushed };
            for (const Binding& b : bindings)
            {
                if (b.set == pushed) continue;
                const auto size = std::ranges::find(plan.sizes, b.type, &vk::DescriptorPoolSize::type);
                if (size != plan.sizes.end()) size->descriptorCount += b.count;
                else plan.sizes.emplace_back(b.type, b.count);
                if (!plan.indices.empty() && plan.indices.back() == b.set) continue;   // sorted by set
                plan.indices.push_back(b.set);
                plan.layouts.push_back(layouts[b.set]);
            }
            return plan;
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
        if (set_count > SetPlan::max_sets)
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType, .message = std::format("set {} is out of reach: {} sets at most", set_count - 1, SetPlan::max_sets) } };
        const auto pushed = set_to_push(*bindings, vkl::global::gpu->api());
        std::vector<vk::UniqueDescriptorSetLayout> owned;   // unique until handed to Layout: an error midway leaks nothing
        for (std::uint32_t set = 0; set < set_count; ++set)
        {
            std::vector<vk::DescriptorSetLayoutBinding> entries;
            for (const Binding& b : *bindings)
                if (b.set == set) entries.emplace_back(b.binding, b.type, b.count, b.stages);
            auto [result, layout] = device.createDescriptorSetLayoutUnique(vk::DescriptorSetLayoutCreateInfo{}
                                                                                    .setBindings(entries)
                                                                                    .setFlags(set == pushed ? vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptor
                                                                                                            : vk::DescriptorSetLayoutCreateFlags{}));
            if (result != vk::Result::eSuccess)
                return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = std::format("vkCreateDescriptorSetLayout: {}", vk::to_string(result)) } };
            vkl::debug::name(device, *layout, "{} set {}", name, set);
            owned.push_back(std::move(layout));
        }

        std::vector<vk::DescriptorSetLayout> sets;
        for (const auto& layout : owned) sets.push_back(*layout);
        std::vector<vk::PushConstantRange> ranges;
        if (push) ranges.emplace_back(push->stages, push->offset, push->size);
        auto [result, pipeline_layout] = device.createPipelineLayoutUnique(vk::PipelineLayoutCreateInfo{}.setSetLayouts(sets).setPushConstantRanges(ranges));
        if (result != vk::Result::eSuccess)
            return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = std::format("vkCreatePipelineLayout: {}", vk::to_string(result)) } };
        vkl::debug::name(device, *pipeline_layout, "{} layout", name);

        for (auto& layout : owned) static_cast<void>(layout.release());   // Layout owns them now (retired in its destructor)
        SetPlan plan = plan_sets(*bindings, sets, pushed);
        return vkl::make_ref<Layout>(Key{}, vkl::global::gpu, std::move(*bindings), push, std::move(sets), std::move(plan), pipeline_layout.release());
    }

    Layout::Layout(Key, vkl::ref_ptr<vkl::GpuContext> ctx, std::vector<Binding> bindings, std::optional<PushConstants> push,
                   std::vector<vk::DescriptorSetLayout> sets, SetPlan plan, vk::PipelineLayout layout) noexcept
        : ctx_{ std::move(ctx) }
        , bindings_{ std::move(bindings) }
        , push_{ push }
        , sets_{ std::move(sets) }
        , plan_{ std::move(plan) }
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
