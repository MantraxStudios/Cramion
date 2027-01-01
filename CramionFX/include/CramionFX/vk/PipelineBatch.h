#ifndef CRAMION_VK_PIPELINE_BATCH_H
#define CRAMION_VK_PIPELINE_BATCH_H

#include "CramionFX/vk/VulkanCommon.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace cramion::gfx {

class VulkanDevice;

// Pipelines creados en varios hilos. Crear uno es compilar sus shaders para esta GPU:
// con la cache vacia (la primera vez, o con otro controlador) cuesta de milisegundos a
// segundos, y el motor tiene casi doscientos. Mientras vive una tanda, los que se crean
// en su hilo dentro de `into` solo se apuntan (con una copia entera de su descripcion) y
// los crean otros hilos; `finish` espera a que esten todos.
//
//   PipelineBatch batch(device);
//   PipelineBatch::into(pipeline_, [&] { return compat::makeGraphicsPipeline(device, info); });
//   batch.finish();
//
// Hasta `finish`, pipeline_ sigue vacio, no se puede mover de sitio y su layout tiene que
// seguir vivo. Lo demas de la descripcion puede ser local, tambien los modulos de
// shaders::loadModule (la tanda tiene los suyos). Sin tanda, `into` lo crea en el momento.
class PipelineBatch {
public:
    explicit PipelineBatch(const VulkanDevice& device);
    ~PipelineBatch();  // deja lo que falte y espera a lo que este a medias
    PipelineBatch(const PipelineBatch&) = delete;
    PipelineBatch& operator=(const PipelineBatch&) = delete;

    // Todos hechos. Lanza el primer fallo.
    void finish();

    // `make` crea uno con compat::makeGraphicsPipeline o compat::makeComputePipeline.
    template <typename Make>
    static void into(vk::raii::Pipeline& out, Make&& make) {
        const Destination destination(out);
        vk::raii::Pipeline made = make();
        if (!destination.taken()) out = std::move(made);
    }

    // Mientras vive, en este hilo se crean en el momento: los que se usan nada mas
    // crearlos, o con un layout que no dura.
    class Immediate {
    public:
        Immediate();
        ~Immediate();
        Immediate(const Immediate&) = delete;
        Immediate& operator=(const Immediate&) = delete;

    private:
        PipelineBatch* paused_;
    };
    // Mientras vive, los que se apuntan en este hilo se quedan vacios si fallan (con un
    // aviso): la pasada tiene otro camino sin ellos. `otherwise` se llama entonces, en el
    // hilo de la tanda y con todos acabados.
    class Optional {
    public:
        explicit Optional(std::function<void()> otherwise = [] {});
        ~Optional();
        Optional(const Optional&) = delete;
        Optional& operator=(const Optional&) = delete;

    private:
        std::function<void()> otherwise_;
        const std::function<void()>* before_;
    };

    // --- Para compat::make*Pipeline y shaders::loadModule ---
    // La de este hilo, o nullptr.
    static PipelineBatch* current();
    // true: apuntado (el que lo pide devuelve uno vacio). false: fuera de `into`, o lleva
    // algo que aqui no se sabe copiar: se crea en el momento.
    bool take(const vk::GraphicsPipelineCreateInfo& info, const char* name);
    bool take(const vk::ComputePipelineCreateInfo& info, const char* name);
    vk::raii::ShaderModule loadModule(const std::string& file_name);

private:
    // Donde va el pipeline que se cree ahora en este hilo.
    class Destination {
    public:
        explicit Destination(vk::raii::Pipeline& out);
        ~Destination();
        Destination(const Destination&) = delete;
        Destination& operator=(const Destination&) = delete;
        bool taken() const;

    private:
        vk::raii::Pipeline* before_;
        bool before_taken_;
    };

    struct Impl;
    std::unique_ptr<Impl> impl_;
    PipelineBatch* outer_ = nullptr;  // la que habia en este hilo
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_PIPELINE_BATCH_H
