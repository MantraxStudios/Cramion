#pragma once

// CramionCore: la capa de juego sobre CramionFX. Un solo include:
//
//   #include <CramionCore/CramionCore.h>
//
//   cramion::ecs::World world;                         // ECS (EnTT)
//   auto coche = world.create("Coche");
//   coche.add<cramion::ecs::MeshRenderer>().model = ...; // AssetRef por UUID
//   cramion::ecs::saveScene(world, "Assets/Scenes/Demo.crscene");
//
//   cramion::ecs::RenderSync sync(asset_manager);      // mundo -> renderizador
//   sync.reset(scene);
//   ... cada frame: scene.update(); sync.sync(world, scene, renderer, dt); renderer.drawFrame(scene);

#include "CramionCore/Uuid.h"
#include "CramionCore/asset/AssetDatabase.h"
#include "CramionCore/anim/Keyframes.h"
#include "CramionCore/cinematics/Cinematics.h"
#include "CramionCore/asset/AssetManager.h"
#include "CramionCore/asset/AssetTypes.h"
#include "CramionCore/asset/Importer.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/MathUtil.h"
#include "CramionCore/ecs/ModelInstantiation.h"
#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/ecs/RenderSync.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/Tags.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/physics/Particles.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSettings.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/project/Project.h"
#include "CramionCore/terrain/Terrain.h"
#include "CramionCore/foliage/Foliage.h"
#include "CramionCore/fire/Fire.h"
#include "CramionCore/fire/FireVolume.h"
#include "CramionCore/terrain/TerrainTools.h"
#include "CramionCore/water/Water.h"
#include "CramionCore/water/WaterOptics.h"
#include "CramionCore/ecs/Prefab.h"
#include "CramionCore/navigation/Navigation.h"
#include "CramionCore/voxel/Voxel.h"
#include "CramionCore/audio/Audio.h"
#include "CramionCore/scripting/Scripting.h"
#include "CramionCore/ui/UI.h"
