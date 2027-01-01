#include "CramionFX/vk/SurfaceShaderBuilder.h"

#include "CramionFX/vk/SkinnedPass.h"
#include "CramionFX/vk/VulkanDevice.h"

#include <exception>
#include <utility>

namespace cramion::gfx {

SurfacePipelines makeSurfacePipelines(const VulkanDevice& device, const SkinnedPass& pass, const SurfaceShaderCode& code) {
    SurfacePipelines made;
    made.main = pass.createSurfacePipeline(device, code.vertex, code.fragment, code.transparent);
    if (!code.shadow_vertex.empty() && !code.transparent) {
        made.shadows[0] = pass.createSurfaceShadowPipeline(device, code.shadow_vertex, false);
        made.shadows[1] = pass.createSurfaceShadowPipeline(device, code.shadow_vertex, true);
    }
    return made;
}

std::shared_ptr<SurfacePipelines> SurfaceShaderBuilder::build(const SurfaceShaderCode& code, std::string* error) {
    {
        const std::lock_guard lock(mutex_);
        if (closed_) {
            if (error) *error = "el renderizador ya se cerro";
            return nullptr;
        }
        ++building_;
    }
    std::shared_ptr<SurfacePipelines> made;
    try {
        made = std::make_shared<SurfacePipelines>(makeSurfacePipelines(device_, pass_, code));
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
    const std::lock_guard lock(mutex_);
    std::erase_if(made_, [](const std::weak_ptr<SurfacePipelines>& other) { return other.expired(); });
    if (made) made_.push_back(made);
    --building_;
    done_.notify_all();
    return made;
}

void SurfaceShaderBuilder::close() {
    std::unique_lock lock(mutex_);
    closed_ = true;
    done_.wait(lock, [this] { return building_ == 0; });
    for (const std::weak_ptr<SurfacePipelines>& other : made_) {
        if (const std::shared_ptr<SurfacePipelines> made = other.lock()) *made = SurfacePipelines{};
    }
    made_.clear();
}

}  // namespace cramion::gfx
