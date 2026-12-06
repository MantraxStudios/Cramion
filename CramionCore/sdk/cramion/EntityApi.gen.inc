// GENERADO por cramion_sdkgen: los metodos y propiedades de la API de las entidades
// (Entity:metodo, Entity.propiedad). Se incluye dentro de cramion::Entity.
/// entity().addCharacterVelocity(Vec3)
/// Suma velocidad a su CharacterController (empujones, saltos)
template <typename T0 = Value>
Value addCharacterVelocity(const T0& vec = {}) const {
    return call("addCharacterVelocity", Values{Value(vec)});
}
/// entity().addClothImpulse(Vec3(0, 0, 3))
/// empujon a su tela (m/s a cada particula libre)
/// Devuelve: bool
template <typename T0 = Value>
Value addClothImpulse(const T0& arg = {}) const {
    return call("addClothImpulse", Values{Value(arg)});
}
/// entity().addComponent("MeshCollider")
/// anade un componente por su nombre (caja/esfera/capsula: con la medida de la malla)
/// Devuelve: bool
template <typename T0 = Value>
Value addComponent(const T0& texto = {}) const {
    return call("addComponent", Values{Value(texto)});
}
/// entity().addForce2D(Vec3(0, 5, 0), "impulse")
/// Rigidbody2D: fuerza (force, impulse, velocity)
template <typename T0 = Value, typename T1 = Value>
Value addForce2D(const T0& arg = {}, const T1& texto = {}) const {
    return call("addForce2D", Values{Value(arg), Value(texto)});
}
/// entity().addForceAtPosition2D(fuerza, punto, "impulse")
/// fuerza en un punto (tambien gira)
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value addForceAtPosition2D(const T0& fuerza = {}, const T1& punto = {}, const T2& texto = {}) const {
    return call("addForceAtPosition2D", Values{Value(fuerza), Value(punto), Value(texto)});
}
/// entity().addImpulse(Vec3)
/// impulso
template <typename T0 = Value>
Value addImpulse(const T0& vec = {}) const {
    return call("addImpulse", Values{Value(vec)});
}
/// entity().addRagdollForce(Vec3, "Spine")
/// Empujon al ragdoll (en un hueso o un punto)
/// Devuelve: booleano
template <typename T0 = Value, typename T1 = Value>
Value addRagdollForce(const T0& vec = {}, const T1& texto = {}) const {
    return call("addRagdollForce", Values{Value(vec), Value(texto)});
}
/// entity().addSoftBodyImpulse(Vec3(0, 5, 0))
/// empujon a su cuerpo blando (m/s a cada particula)
/// Devuelve: bool
template <typename T0 = Value>
Value addSoftBodyImpulse(const T0& arg = {}) const {
    return call("addSoftBodyImpulse", Values{Value(arg)});
}
/// entity().addSplinePoint(Vec3, ancho)
/// Spline: anade un punto al final (la crea si no tiene)
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value>
Value addSplinePoint(const T0& vec = {}, const T1& ancho = {}) const {
    return call("addSplinePoint", Values{Value(vec), Value(ancho)});
}
/// entity().addTorque(Vec3)
/// par de giro
template <typename T0 = Value>
Value addTorque(const T0& vec = {}) const {
    return call("addTorque", Values{Value(vec)});
}
/// entity().addTorque2D(par, "impulse")
/// giro en el plano
template <typename T0 = Value, typename T1 = Value>
Value addTorque2D(const T0& par = {}, const T1& texto = {}) const {
    return call("addTorque2D", Values{Value(par), Value(texto)});
}
/// entity.alpha: transparencia de su UIImage/UIText (numero)
Value alpha() const { return get("alpha"); }
void setAlpha(const Value& v) const { set("alpha", v); }
/// entity.angularVelocity2D: giro de su Rigidbody2D (grados/s) (numero)
Value angularVelocity2D() const { return get("angularVelocity2D"); }
void setAngularVelocity2D(const Value& v) const { set("angularVelocity2D", v); }
/// entity().animatorCurve("Pisada")
/// valor de una curva de los clips que suenan (Animator.GetFloat de una curva)
/// Devuelve: numero
template <typename T0 = Value>
Value animatorCurve(const T0& texto = {}) const {
    return call("animatorCurve", Values{Value(texto)});
}
/// entity().animatorState()
/// nombre del estado actual del Animator
/// Devuelve: texto
template <typename... Mas>
Value animatorState(Mas&&... mas) const {
    return call("animatorState", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().animatorStateTime()
/// segundos en el estado actual del Animator
/// Devuelve: numero
template <typename... Mas>
Value animatorStateTime(Mas&&... mas) const {
    return call("animatorStateTime", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().attachToBone(modelo, "RightHand", offset, giro)
/// Sigue a un hueso (Bone Socket)
/// Devuelve: booleano
template <typename T0 = Value, typename T1 = Value, typename T2 = Value, typename T3 = Value>
Value attachToBone(const T0& modelo = {}, const T1& texto = {}, const T2& offset = {}, const T3& giro = {}) const {
    return call("attachToBone", Values{Value(modelo), Value(texto), Value(offset), Value(giro)});
}
/// entity.audioOcclusion: oclusion de su Audio Listener (true/false) (bool)
Value audioOcclusion() const { return get("audioOcclusion"); }
void setAudioOcclusion(const Value& v) const { set("audioOcclusion", v); }
/// entity().blendShapeCount()
/// Cuantas formas de mezcla tiene su modelo
/// Devuelve: numero
template <typename... Mas>
Value blendShapeCount(Mas&&... mas) const {
    return call("blendShapeCount", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().blendShapeName(0)
/// Nombre de la forma de mezcla de ese indice
/// Devuelve: texto o nil
template <typename T0 = Value>
Value blendShapeName(const T0& valor = {}) const {
    return call("blendShapeName", Values{Value(valor)});
}
/// entity.castShadows: su MeshRenderer proyecta sombra (bool)
Value castShadows() const { return get("castShadows"); }
void setCastShadows(const Value& v) const { set("castShadows", v); }
/// entity().cellToWorld(x, y)
/// Tilemap: centro de una celda en el mundo
/// Devuelve: Vec3
template <typename T0 = Value, typename T1 = Value>
Value cellToWorld(const T0& x = {}, const T1& y = {}) const {
    return call("cellToWorld", Values{Value(x), Value(y)});
}
/// entity().characterState()
/// Estado de su CharacterController
/// Devuelve: nil o {grounded, groundState, crouching, velocity, groundNormal, groundPoint, groundVelocity, ground, flags, jumps}
template <typename... Mas>
Value characterState(Mas&&... mas) const {
    return call("characterState", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().clearSplinePoints()
/// Spline: quita todos los puntos
template <typename... Mas>
Value clearSplinePoints(Mas&&... mas) const {
    return call("clearSplinePoints", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().closestSplineDistance(posicion)
/// Spline: distancia en la curva del punto mas cercano
/// Devuelve: numero
template <typename T0 = Value>
Value closestSplineDistance(const T0& posicion = {}) const {
    return call("closestSplineDistance", Values{Value(posicion)});
}
/// entity().closestSplinePoint(posicion)
/// Spline: el punto de la curva mas cercano
/// Devuelve: Vec3
template <typename T0 = Value>
Value closestSplinePoint(const T0& posicion = {}) const {
    return call("closestSplinePoint", Values{Value(posicion)});
}
/// entity.color: Vec3 color de su UIImage/UIText (Vec3)
Value color() const { return get("color"); }
void setColor(const Value& v) const { set("color", v); }
/// entity().crossFade("Golpe", 0.1, true)
/// salta a un estado del Animator por su nombre (fundido; true = inercial)
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value crossFade(const T0& texto = {}, const T1& valor = {}, const T2& activar = {}) const {
    return call("crossFade", Values{Value(texto), Value(valor), Value(activar)});
}
/// entity().crossFadeLayer("Torso", "Apuntar", 0.2)
/// salta a un estado de una capa con fundido
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value crossFadeLayer(const T0& texto = {}, const T1& texto2 = {}, const T2& valor = {}) const {
    return call("crossFadeLayer", Values{Value(texto), Value(texto2), Value(valor)});
}
/// entity().damage(cantidad, punto, fuerza)
/// Destructible: quita vida (se rompe al llegar a 0)
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value damage(const T0& cantidad = {}, const T1& punto = {}, const T2& fuerza = {}) const {
    return call("damage", Values{Value(cantidad), Value(punto), Value(fuerza)});
}
/// entity().despawnCrowd()
/// Crowd Spawner: quita su multitud
template <typename... Mas>
Value despawnCrowd(Mas&&... mas) const {
    return call("despawnCrowd", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().detachFromBone()
/// Deja de seguir al hueso
template <typename... Mas>
Value detachFromBone(Mas&&... mas) const {
    return call("detachFromBone", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().distanceTo(otra)
/// distancia a otro objeto
/// Devuelve: numero
template <typename T0 = Value>
Value distanceTo(const T0& otra = {}) const {
    return call("distanceTo", Values{Value(otra)});
}
/// entity().dontDestroyOnLoad(conservar)
/// el objeto (su raiz) no se destruye al cambiar de escena (false: vuelve a ser de la escena)
template <typename T0 = Value>
Value dontDestroyOnLoad(const T0& conservar = {}) const {
    return call("dontDestroyOnLoad", Values{Value(conservar)});
}
/// entity.dropdownText: Desplegable: texto de la elegida (texto)
Value dropdownText() const { return get("dropdownText"); }
/// entity.dropdownValue: Desplegable: la elegida (desde 1) (numero)
Value dropdownValue() const { return get("dropdownValue"); }
void setDropdownValue(const Value& v) const { set("dropdownValue", v); }
/// entity.effectParticles: particulas vivas de su VisualEffect (numero)
Value effectParticles() const { return get("effectParticles"); }
/// entity().equals(otra)
/// es la misma entidad?
/// Devuelve: bool
template <typename T0 = Value>
Value equals(const T0& otra = {}) const {
    return call("equals", Values{Value(otra)});
}
/// entity.fillAmount: relleno de su UIImage (0..1; con Relleno horizontal, vertical o radial) (numero)
Value fillAmount() const { return get("fillAmount"); }
void setFillAmount(const Value& v) const { set("fillAmount", v); }
/// entity().find("hijo")
/// un hijo por nombre
/// Devuelve: Entity
template <typename T0 = Value>
Value find(const T0& texto = {}) const {
    return call("find", Values{Value(texto)});
}
/// entity().fitColliderToMesh()
/// ajusta su BoxCollider/SphereCollider/CapsuleCollider al AABB de su malla
/// Devuelve: bool
template <typename... Mas>
Value fitColliderToMesh(Mas&&... mas) const {
    return call("fitColliderToMesh", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.flipX: voltea su sprite (bool)
Value flipX() const { return get("flipX"); }
void setFlipX(const Value& v) const { set("flipX", v); }
/// entity().fracture(punto, fuerza)
/// Destructible: se rompe ya (fuerza en m/s hacia fuera)
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value>
Value fracture(const T0& punto = {}, const T1& fuerza = {}) const {
    return call("fracture", Values{Value(punto), Value(fuerza)});
}
/// entity.gear: marcha del Vehicle (numero)
Value gear() const { return get("gear"); }
/// entity().getBehaviorTree()
/// su BehaviorTree (bt:get/set/start/stop/finishTask) o nil
/// Devuelve: BehaviorTree
template <typename... Mas>
Value getBehaviorTree(Mas&&... mas) const {
    return call("getBehaviorTree", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().getBlendShapeWeight("Blink")
/// Peso de una forma de mezcla (nombre o indice): el puesto en su MeshRenderer o el de por defecto del modelo
/// Devuelve: numero
template <typename T0 = Value>
Value getBlendShapeWeight(const T0& texto = {}) const {
    return call("getBlendShapeWeight", Values{Value(texto)});
}
/// entity().getBonePosition("Head")
/// Posicion del hueso en el mundo
/// Devuelve: Vec3 o nil
template <typename T0 = Value>
Value getBonePosition(const T0& texto = {}) const {
    return call("getBonePosition", Values{Value(texto)});
}
/// entity().getBoneRotation("Head")
/// Giro del hueso en el mundo
/// Devuelve: Quat o nil
template <typename T0 = Value>
Value getBoneRotation(const T0& texto = {}) const {
    return call("getBoneRotation", Values{Value(texto)});
}
/// entity().getBones()
/// Nombres de los huesos
/// Devuelve: lista de texto
template <typename... Mas>
Value getBones(Mas&&... mas) const {
    return call("getBones", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().getDropdownOptions()
/// Desplegable: lista de opciones
/// Devuelve: lista de texto
template <typename... Mas>
Value getDropdownOptions(Mas&&... mas) const {
    return call("getDropdownOptions", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().getEffectFloat("Rate")
/// valor actual de un parametro (o nil)
/// Devuelve: numero
template <typename T0 = Value>
Value getEffectFloat(const T0& texto = {}) const {
    return call("getEffectFloat", Values{Value(texto)});
}
/// entity().getField("Light", "intensity")
/// campo de cualquier componente
/// Devuelve: valor
template <typename T0 = Value, typename T1 = Value>
Value getField(const T0& texto = {}, const T1& texto2 = {}) const {
    return call("getField", Values{Value(texto), Value(texto2)});
}
/// entity().getFields("Ragdoll")
/// todos los campos de un componente
/// Devuelve: objeto
template <typename T0 = Value>
Value getFields(const T0& texto = {}) const {
    return call("getFields", Values{Value(texto)});
}
/// entity().getNetVar("vida")
/// red: lee una variable sincronizada
/// Devuelve: valor
template <typename T0 = Value>
Value getNetVar(const T0& texto = {}) const {
    return call("getNetVar", Values{Value(texto)});
}
/// entity().getSplineControlPoint(1)
/// Spline: punto de control (mundo) o nil
/// Devuelve: Vec3
template <typename T0 = Value>
Value getSplineControlPoint(const T0& valor = {}) const {
    return call("getSplineControlPoint", Values{Value(valor)});
}
/// entity().getStateMachine()
/// su StateMachine (sm.go/trigger/get/set) o nil
/// Devuelve: StateMachine
template <typename... Mas>
Value getStateMachine(Mas&&... mas) const {
    return call("getStateMachine", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().getTile(x, y, capa)
/// Tilemap: lo que hay en una celda
/// Devuelve: numero
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value getTile(const T0& x = {}, const T1& y = {}, const T2& capa = {}) const {
    return call("getTile", Values{Value(x), Value(y), Value(capa)});
}
/// entity.groupAlpha: opacidad de su UICanvasGroup (todo lo de dentro; a un elemento de la interfaz o un Canvas sin grupo se le pone) (numero)
Value groupAlpha() const { return get("groupAlpha"); }
void setGroupAlpha(const Value& v) const { set("groupAlpha", v); }
/// entity().hasComponent("Rigidbody")
/// tiene ese componente?
/// Devuelve: bool
template <typename T0 = Value>
Value hasComponent(const T0& texto = {}) const {
    return call("hasComponent", Values{Value(texto)});
}
/// entity.health: vida de su Destructible (numero)
Value health() const { return get("health"); }
/// entity.interactable: su boton/slider/campo/casilla/desplegable responde (bool)
Value interactable() const { return get("interactable"); }
void setInteractable(const Value& v) const { set("interactable", v); }
/// entity.isBroken: su Destructible ya se rompio (bool)
Value isBroken() const { return get("isBroken"); }
/// entity().isCrouching()
/// Su CharacterController esta agachado?
/// Devuelve: booleano
template <typename... Mas>
Value isCrouching(Mas&&... mas) const {
    return call("isCrouching", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().isDontDestroyOnLoad()
/// sobrevive a los cambios de escena (DontDestroyOnLoad en el o en su raiz)?
/// Devuelve: bool
template <typename... Mas>
Value isDontDestroyOnLoad(Mas&&... mas) const {
    return call("isDontDestroyOnLoad", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().isEffectPlaying()
/// esta emitiendo?
/// Devuelve: bool
template <typename... Mas>
Value isEffectPlaying(Mas&&... mas) const {
    return call("isEffectPlaying", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().isMine()
/// red: este objeto lo controlas tu (sin red, siempre)
/// Devuelve: bool
template <typename... Mas>
Value isMine(Mas&&... mas) const {
    return call("isMine", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().isMontagePlaying()
/// suena un montage?
/// Devuelve: bool
template <typename... Mas>
Value isMontagePlaying(Mas&&... mas) const {
    return call("isMontagePlaying", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.isMoving: Su NavAgent va hacia un destino (booleano)
Value isMoving() const { return get("isMoving"); }
/// entity.isOnNavLink: Su NavAgent esta cruzando un NavMeshLink (un salto, una escalera...) (booleano)
Value isOnNavLink() const { return get("isOnNavLink"); }
/// entity().isPlayingSound()
/// suena?
/// Devuelve: bool
template <typename... Mas>
Value isPlayingSound(Mas&&... mas) const {
    return call("isPlayingSound", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().isSleeping2D()
/// el cuerpo 2D esta dormido
/// Devuelve: bool
template <typename... Mas>
Value isSleeping2D(Mas&&... mas) const {
    return call("isSleeping2D", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().layerState("Torso")
/// estado que suena en una capa del Animator
/// Devuelve: texto
template <typename T0 = Value>
Value layerState(const T0& texto = {}) const {
    return call("layerState", Values{Value(texto)});
}
/// entity().layerWeight("Torso")
/// peso de una capa del Animator
/// Devuelve: numero
template <typename T0 = Value>
Value layerWeight(const T0& texto = {}) const {
    return call("layerWeight", Values{Value(texto)});
}
/// entity.mesh: malla creada por codigo de su MeshRenderer (Mesh)
Value mesh() const { return get("mesh"); }
void setMesh(const Value& v) const { set("mesh", v); }
/// entity().montageJumpToSection("Final")
/// salta a una seccion del clip del montage
template <typename T0 = Value>
Value montageJumpToSection(const T0& texto = {}) const {
    return call("montageJumpToSection", Values{Value(texto)});
}
/// entity().montageSection()
/// seccion del montage en la que va
/// Devuelve: texto
template <typename... Mas>
Value montageSection(Mas&&... mas) const {
    return call("montageSection", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().montageTime()
/// segundo del clip del montage
/// Devuelve: numero
template <typename... Mas>
Value montageTime(Mas&&... mas) const {
    return call("montageTime", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.motionClip: clip que eligio el Motion Matching (texto)
Value motionClip() const { return get("motionClip"); }
/// entity().movePosition2D(Vec3(x, y, 0))
/// lleva el cuerpo 2D ahi (sin chocar)
template <typename T0 = Value>
Value movePosition2D(const T0& arg = {}) const {
    return call("movePosition2D", Values{Value(arg)});
}
/// entity().moveTo(Vec3)
/// Su NavAgent camina hasta alli por la malla
/// Devuelve: booleano
template <typename T0 = Value>
Value moveTo(const T0& vec = {}) const {
    return call("moveTo", Values{Value(vec)});
}
/// entity.navAgentType: Tipo de agente de su NavAgent (el nombre) (texto)
Value navAgentType() const { return get("navAgentType"); }
/// entity.navVelocity: Velocidad de su NavAgent (Vec3)
Value navVelocity() const { return get("navVelocity"); }
/// entity.netId: red: id del objeto (0 = no es de red) (numero)
Value netId() const { return get("netId"); }
/// entity.netOwner: red: id del jugador dueno (numero)
Value netOwner() const { return get("netOwner"); }
/// entity().pauseEffect(true)
/// pausa o sigue la simulacion
template <typename T0 = Value>
Value pauseEffect(const T0& activar = {}) const {
    return call("pauseEffect", Values{Value(activar)});
}
/// entity().playAnimation("Correr", true)
/// clip del Animator
template <typename T0 = Value, typename T1 = Value>
Value playAnimation(const T0& texto = {}, const T1& activar = {}) const {
    return call("playAnimation", Values{Value(texto), Value(activar)});
}
/// entity().playEffect()
/// VisualEffect: empieza (o reinicia) el efecto
template <typename... Mas>
Value playEffect(Mas&&... mas) const {
    return call("playEffect", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().playMontage("Golpe", {slot = "Torso", blendIn = 0.1, blendOut = 0.2, speed = 1, section = "Inicio"})
/// reproduce un clip puntual sobre el grafo (cuerpo entero o la capa del slot) y vuelve solo
/// Devuelve: numero (id)
template <typename T0 = Value, typename T1 = Value>
Value playMontage(const T0& texto = {}, const T1& tabla = {}) const {
    return call("playMontage", Values{Value(texto), Value(tabla)});
}
/// entity().playSound()
/// suena su Audio Source
template <typename... Mas>
Value playSound(Mas&&... mas) const {
    return call("playSound", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().playSplineFollower()
/// SplineFollower: empieza a moverse
template <typename... Mas>
Value playSplineFollower(Mas&&... mas) const {
    return call("playSplineFollower", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().playSpriteAnimation("Correr", reiniciar)
/// SpriteAnimator: cambia de clip (true si existe)
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value>
Value playSpriteAnimation(const T0& texto = {}, const T1& reiniciar = {}) const {
    return call("playSpriteAnimation", Values{Value(texto), Value(reiniciar)});
}
/// entity.quaternion: Quat de su giro (Quat)
Value quaternion() const { return get("quaternion"); }
/// entity.ragdoll: Ragdoll activado (true/false) (booleano)
Value ragdoll() const { return get("ragdoll"); }
void setRagdoll(const Value& v) const { set("ragdoll", v); }
/// entity.remainingDistance: Metros que le quedan por el camino (numero)
Value remainingDistance() const { return get("remainingDistance"); }
/// entity().removeComponent("MeshCollider")
/// quita un componente
/// Devuelve: bool
template <typename T0 = Value>
Value removeComponent(const T0& texto = {}) const {
    return call("removeComponent", Values{Value(texto)});
}
/// entity().resetBone("Head")
/// Quita los cambios del hueso
template <typename T0 = Value>
Value resetBone(const T0& texto = {}) const {
    return call("resetBone", Values{Value(texto)});
}
/// entity().resetBones()
/// Quita los cambios de todos los huesos
template <typename... Mas>
Value resetBones(Mas&&... mas) const {
    return call("resetBones", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().resetCloth()
/// su tela (Cloth) vuelve a la pose de reposo
/// Devuelve: bool
template <typename... Mas>
Value resetCloth(Mas&&... mas) const {
    return call("resetCloth", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().resetSoftBody()
/// su cuerpo blando vuelve a su forma, quieto
/// Devuelve: bool
template <typename... Mas>
Value resetSoftBody(Mas&&... mas) const {
    return call("resetSoftBody", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().rootMotionDelta()
/// root motion del ultimo frame (mundo; yaw en grados)
/// Devuelve: {position, yaw}
template <typename... Mas>
Value rootMotionDelta(Mas&&... mas) const {
    return call("rootMotionDelta", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().rpc(nombre, destino, fiable, ...)
/// red: RPC de este objeto (destino: "Servidor", "Dueno", "Todos", "Otros" o el id de un jugador; fiable: true por defecto); llega a sus scripts (On Net RPC / onRpc) en los que toca
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value, typename T2 = Value, typename... Mas>
Value rpc(const T0& nombre = {}, const T1& destino = {}, const T2& fiable = {}, Mas&&... mas) const {
    return call("rpc", Values{Value(nombre), Value(destino), Value(fiable), Value(std::forward<Mas>(mas))...});
}
/// entity.rpm: rpm del motor del Vehicle (numero)
Value rpm() const { return get("rpm"); }
/// entity.scrollContentHeight: Scroll View: alto del contenido (numero)
Value scrollContentHeight() const { return get("scrollContentHeight"); }
/// entity().scrollToFraction(0)
/// Scroll View: 0 = arriba, 1 = abajo del todo
template <typename T0 = Value>
Value scrollToFraction(const T0& valor = {}) const {
    return call("scrollToFraction", Values{Value(valor)});
}
/// entity.scrollX: Scroll View: desplazamiento horizontal (numero)
Value scrollX() const { return get("scrollX"); }
void setScrollX(const Value& v) const { set("scrollX", v); }
/// entity.scrollY: Scroll View: desplazamiento vertical (numero)
Value scrollY() const { return get("scrollY"); }
void setScrollY(const Value& v) const { set("scrollY", v); }
/// entity().sendEffectEvent("Explode")
/// evento del bloque Spawn 'Al recibir un evento'
template <typename T0 = Value>
Value sendEffectEvent(const T0& texto = {}) const {
    return call("sendEffectEvent", Values{Value(texto)});
}
/// entity().setAnimatorBool("saltando", true)
/// parametro bool del Animator Controller
template <typename T0 = Value, typename T1 = Value>
Value setAnimatorBool(const T0& texto = {}, const T1& activar = {}) const {
    return call("setAnimatorBool", Values{Value(texto), Value(activar)});
}
/// entity().setAnimatorFloat("velocidad", 1.0)
/// parametro del Animator Controller
template <typename T0 = Value, typename T1 = Value>
Value setAnimatorFloat(const T0& texto = {}, const T1& valor = {}) const {
    return call("setAnimatorFloat", Values{Value(texto), Value(valor)});
}
/// entity().setAnimatorTrigger("atacar")
/// trigger del Animator Controller
template <typename T0 = Value>
Value setAnimatorTrigger(const T0& texto = {}) const {
    return call("setAnimatorTrigger", Values{Value(texto)});
}
/// entity().setBlendShapeWeight("Blink", 1.0)
/// Peso de una forma de mezcla (nombre o indice; 0..1, puede pasar de 1) en su MeshRenderer (o en el del primer hijo con formas). Una animacion que la mueva manda sobre este peso
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value>
Value setBlendShapeWeight(const T0& texto = {}, const T1& valor = {}) const {
    return call("setBlendShapeWeight", Values{Value(texto), Value(valor)});
}
/// entity().setBoneOffset("Hips", Vec3)
/// Desplaza el hueso
template <typename T0 = Value, typename T1 = Value>
Value setBoneOffset(const T0& texto = {}, const T1& vec = {}) const {
    return call("setBoneOffset", Values{Value(texto), Value(vec)});
}
/// entity().setBoneRotation("Head", Vec3 grados, peso)
/// Gira el hueso encima de la animacion
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value setBoneRotation(const T0& texto = {}, const T1& arg = {}, const T2& peso = {}) const {
    return call("setBoneRotation", Values{Value(texto), Value(arg), Value(peso)});
}
/// entity().setBoneScale("Head", 1.2)
/// Escala el hueso
template <typename T0 = Value, typename T1 = Value>
Value setBoneScale(const T0& texto = {}, const T1& valor = {}) const {
    return call("setBoneScale", Values{Value(texto), Value(valor)});
}
/// entity().setDropdownOptions({"Baja", "Alta"})
/// Desplegable: cambia las opciones
template <typename T0 = Value>
Value setDropdownOptions(const T0& tabla = {}) const {
    return call("setDropdownOptions", Values{Value(tabla)});
}
/// entity().setEffectBool("Activo", true)
/// parametro expuesto (bool)
template <typename T0 = Value, typename T1 = Value>
Value setEffectBool(const T0& texto = {}, const T1& activar = {}) const {
    return call("setEffectBool", Values{Value(texto), Value(activar)});
}
/// entity().setEffectColor("Color", Vec3(1, 0.5, 0), 1)
/// parametro expuesto (color y alfa)
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value setEffectColor(const T0& texto = {}, const T1& arg = {}, const T2& valor = {}) const {
    return call("setEffectColor", Values{Value(texto), Value(arg), Value(valor)});
}
/// entity().setEffectFloat("Rate", 200)
/// parametro expuesto (float)
template <typename T0 = Value, typename T1 = Value>
Value setEffectFloat(const T0& texto = {}, const T1& valor = {}) const {
    return call("setEffectFloat", Values{Value(texto), Value(valor)});
}
/// entity().setEffectLocalPlayer(true)
/// presupuesto de VFX: del jugador local (nunca se descarta); en la raiz de una habilidad vale para todo el grupo
template <typename T0 = Value>
Value setEffectLocalPlayer(const T0& activar = {}) const {
    return call("setEffectLocalPlayer", Values{Value(activar)});
}
/// entity().setEffectPriority(2)
/// presupuesto de VFX: con el tope lleno se quedan antes los de mas prioridad (-100..100)
template <typename T0 = Value>
Value setEffectPriority(const T0& valor = {}) const {
    return call("setEffectPriority", Values{Value(valor)});
}
/// entity().setEffectVector("Viento", Vec3(1, 0, 0))
/// parametro expuesto (Vector3)
template <typename T0 = Value, typename T1 = Value>
Value setEffectVector(const T0& texto = {}, const T1& arg = {}) const {
    return call("setEffectVector", Values{Value(texto), Value(arg)});
}
/// entity().setFootGrounding(true)
/// Patas al suelo
template <typename T0 = Value>
Value setFootGrounding(const T0& activar = {}) const {
    return call("setFootGrounding", Values{Value(activar)});
}
/// entity().setGear(marcha)
/// Vehicle con cambio manual: -1 atras, 0 punto muerto, 1..n
template <typename T0 = Value>
Value setGear(const T0& marcha = {}) const {
    return call("setGear", Values{Value(marcha)});
}
/// entity().setIKHint("PieIzq", objetivo)
/// Pole (hacia donde dobla)
template <typename T0 = Value, typename T1 = Value>
Value setIKHint(const T0& texto = {}, const T1& objetivo = {}) const {
    return call("setIKHint", Values{Value(texto), Value(objetivo)});
}
/// entity().setIKTarget("PieIzq", objetivo, huesos)
/// Objetivo de una cadena IK (entidad, Vec3 o nil)
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value setIKTarget(const T0& texto = {}, const T1& objetivo = {}, const T2& huesos = {}) const {
    return call("setIKTarget", Values{Value(texto), Value(objetivo), Value(huesos)});
}
/// entity().setIKWeight("PieIzq", 1)
/// Peso 0..1
template <typename T0 = Value, typename T1 = Value>
Value setIKWeight(const T0& texto = {}, const T1& valor = {}) const {
    return call("setIKWeight", Values{Value(texto), Value(valor)});
}
/// entity().setLayerWeight("Torso", 0.5)
/// peso de una capa del Animator (nombre o numero; 1 = la primera de encima)
template <typename T0 = Value, typename T1 = Value>
Value setLayerWeight(const T0& texto = {}, const T1& valor = {}) const {
    return call("setLayerWeight", Values{Value(texto), Value(valor)});
}
/// entity().setLookAt(objetivo, peso)
/// Mirar con cabeza y cuello
template <typename T0 = Value, typename T1 = Value>
Value setLookAt(const T0& objetivo = {}, const T1& peso = {}) const {
    return call("setLookAt", Values{Value(objetivo), Value(peso)});
}
/// entity().setMaterial(0, "Materials/Brillo.crmat")
/// material .crmat de un hueco de su MeshRenderer
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value>
Value setMaterial(const T0& valor = {}, const T1& texto = {}) const {
    return call("setMaterial", Values{Value(valor), Value(texto)});
}
/// entity().setMaterialParam(parametro, valor, y, z, w)
/// por instancia, sin otro .crmat: "tint" (Vec3), "alpha", "emission", "receiveDecals", "smoothFade" (alpha con fundido suave en vez de tramado), "vertexColor" (bool: el color de vertice del modelo por el color base) o 0/1 = INSTANCE_DATA(i) de su .crshader (x, y, z, w); tint y alpha tambien en su ParticleSystem
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value, typename T2 = Value, typename T3 = Value, typename T4 = Value>
Value setMaterialParam(const T0& parametro = {}, const T1& valor = {}, const T2& y = {}, const T3& z = {}, const T4& w = {}) const {
    return call("setMaterialParam", Values{Value(parametro), Value(valor), Value(y), Value(z), Value(w)});
}
/// entity().setMotionFacing(Vec3)
/// Motion Matching: hacia donde mirar (cero = hacia donde se mueve)
template <typename T0 = Value>
Value setMotionFacing(const T0& vec = {}) const {
    return call("setMotionFacing", Values{Value(vec)});
}
/// entity().setMotionTags("agachado")
/// Motion Matching: solo fotogramas con esas etiquetas
template <typename T0 = Value>
Value setMotionTags(const T0& texto = {}) const {
    return call("setMotionTags", Values{Value(texto)});
}
/// entity().setMotionVelocity(Vec3)
/// Motion Matching (modo Script): velocidad que se pide (m/s)
template <typename T0 = Value>
Value setMotionVelocity(const T0& vec = {}) const {
    return call("setMotionVelocity", Values{Value(vec)});
}
/// entity().setNetVar("vida", 100)
/// red: variable sincronizada (dueno o servidor)
template <typename T0 = Value, typename T1 = Value>
Value setNetVar(const T0& texto = {}, const T1& valor = {}) const {
    return call("setNetVar", Values{Value(texto), Value(valor)});
}
/// entity().setRootMotion("transform")
/// root motion del Animator: off, transform, character, rigidbody o script
template <typename T0 = Value>
Value setRootMotion(const T0& texto = {}) const {
    return call("setRootMotion", Values{Value(texto)});
}
/// entity().setSoundEffect("lowpass", true, 800)
/// lowpass/highpass/echo/reverb/occlusion
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value, typename T2 = Value>
Value setSoundEffect(const T0& texto = {}, const T1& activar = {}, const T2& valor = {}) const {
    return call("setSoundEffect", Values{Value(texto), Value(activar), Value(valor)});
}
/// entity().setSplineControlPoint(1, Vec3)
/// Spline: mueve un punto de control (mundo)
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value>
Value setSplineControlPoint(const T0& valor = {}, const T1& vec = {}) const {
    return call("setSplineControlPoint", Values{Value(valor), Value(vec)});
}
/// entity().setTile(x, y, id, capa)
/// Tilemap: pone una celda (id 0 = vacia, n = celda n-1 del tileset, -k = Rule Tile k)
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value, typename T2 = Value, typename T3 = Value>
Value setTile(const T0& x = {}, const T1& y = {}, const T2& id = {}, const T3& capa = {}) const {
    return call("setTile", Values{Value(x), Value(y), Value(id), Value(capa)});
}
/// entity().setUvRect(x, y, ancho, alto)
/// parte de la textura de su UIImage (atlas de iconos), 0..1 desde arriba a la izquierda
/// Devuelve: bool
template <typename T0 = Value, typename T1 = Value, typename T2 = Value, typename T3 = Value>
Value setUvRect(const T0& x = {}, const T1& y = {}, const T2& ancho = {}, const T3& alto = {}) const {
    return call("setUvRect", Values{Value(x), Value(y), Value(ancho), Value(alto)});
}
/// entity().setVehicleInput(acelerador, direccion, freno, freno de mano)
/// conduce su Vehicle
template <typename T0 = Value, typename T1 = Value, typename T2 = Value, typename T3 = Value>
Value setVehicleInput(const T0& acelerador = {}, const T1& direccion = {}, const T2& freno = {}, const T3& frenoDeMano = {}) const {
    return call("setVehicleInput", Values{Value(acelerador), Value(direccion), Value(freno), Value(frenoDeMano)});
}
/// entity().setupCreatureIK()
/// Configura el IK solo (patas, cuello, cola)
/// Devuelve: booleano
template <typename... Mas>
Value setupCreatureIK(Mas&&... mas) const {
    return call("setupCreatureIK", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().setupPhysBones()
/// Detecta pelo, colas, orejas...
/// Devuelve: numero de cadenas
template <typename... Mas>
Value setupPhysBones(Mas&&... mas) const {
    return call("setupPhysBones", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().setupRagdoll()
/// Genera los huesos del ragdoll
/// Devuelve: numero de huesos
template <typename... Mas>
Value setupRagdoll(Mas&&... mas) const {
    return call("setupRagdoll", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().shiftGear(1)
/// Vehicle: sube (1) o baja (-1) una marcha
template <typename T0 = Value>
Value shiftGear(const T0& valor = {}) const {
    return call("shiftGear", Values{Value(valor)});
}
/// entity().showBones(true)
/// Dibuja los huesos en la Escena
template <typename T0 = Value>
Value showBones(const T0& activar = {}) const {
    return call("showBones", Values{Value(activar)});
}
/// entity.soundOcclusion: paredes que tapan su sonido ahora (-1 = no suena) (numero)
Value soundOcclusion() const { return get("soundOcclusion"); }
/// entity().spawnCrowd()
/// Crowd Spawner: crea (o recrea) la multitud; devuelve cuantos
/// Devuelve: numero
template <typename... Mas>
Value spawnCrowd(Mas&&... mas) const {
    return call("spawnCrowd", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.speed: km/h de su Vehicle (numero)
Value speed() const { return get("speed"); }
/// entity.splineDistance: SplineFollower: donde va (m) (numero)
Value splineDistance() const { return get("splineDistance"); }
void setSplineDistance(const Value& v) const { set("splineDistance", v); }
/// entity.splineLength: metros de su Spline (numero)
Value splineLength() const { return get("splineLength"); }
/// entity().splinePoint(0.5)
/// Spline: punto (mundo) a esa fraccion de la curva
/// Devuelve: Vec3
template <typename T0 = Value>
Value splinePoint(const T0& valor = {}) const {
    return call("splinePoint", Values{Value(valor)});
}
/// entity().splinePointAt(metros)
/// Spline: punto a esa distancia desde el principio
/// Devuelve: Vec3
template <typename T0 = Value>
Value splinePointAt(const T0& metros = {}) const {
    return call("splinePointAt", Values{Value(metros)});
}
/// entity.splinePointCount: puntos de control de su Spline (numero)
Value splinePointCount() const { return get("splinePointCount"); }
/// entity().splineRight(0.5)
/// Spline: derecha de la curva ahi (con el peralte)
/// Devuelve: Vec3
template <typename T0 = Value>
Value splineRight(const T0& valor = {}) const {
    return call("splineRight", Values{Value(valor)});
}
/// entity.splineSpeed: SplineFollower: m/s (numero)
Value splineSpeed() const { return get("splineSpeed"); }
void setSplineSpeed(const Value& v) const { set("splineSpeed", v); }
/// entity().splineTangent(0.5)
/// Spline: direccion de la curva ahi
/// Devuelve: Vec3
template <typename T0 = Value>
Value splineTangent(const T0& valor = {}) const {
    return call("splineTangent", Values{Value(valor)});
}
/// entity.spriteAnimation: clip que suena en su SpriteAnimator (texto)
Value spriteAnimation() const { return get("spriteAnimation"); }
/// entity.spriteAnimationFinished: el clip sin bucle termino (bool)
Value spriteAnimationFinished() const { return get("spriteAnimationFinished"); }
/// entity.spriteColor: Vec3 tinte de su sprite (Vec3)
Value spriteColor() const { return get("spriteColor"); }
void setSpriteColor(const Value& v) const { set("spriteColor", v); }
/// entity.spriteFrame: corte de la hoja de su SpriteRenderer (numero)
Value spriteFrame() const { return get("spriteFrame"); }
void setSpriteFrame(const Value& v) const { set("spriteFrame", v); }
/// entity().stopEffect(borrar)
/// deja de emitir (true = borra las particulas)
template <typename T0 = Value>
Value stopEffect(const T0& borrar = {}) const {
    return call("stopEffect", Values{Value(borrar)});
}
/// entity().stopMontage(0.2)
/// apaga el montage en esos segundos
template <typename T0 = Value>
Value stopMontage(const T0& valor = {}) const {
    return call("stopMontage", Values{Value(valor)});
}
/// entity().stopMoving()
/// Se para
template <typename... Mas>
Value stopMoving(Mas&&... mas) const {
    return call("stopMoving", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().stopSound()
/// para su sonido
template <typename... Mas>
Value stopSound(Mas&&... mas) const {
    return call("stopSound", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().stopSplineFollower()
/// SplineFollower: se para
template <typename... Mas>
Value stopSplineFollower(Mas&&... mas) const {
    return call("stopSplineFollower", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.text: texto de su UIText o campo de texto (texto)
Value text() const { return get("text"); }
void setText(const Value& v) const { set("text", v); }
/// entity.texture: imagen de su UIImage (texto)
Value texture() const { return get("texture"); }
void setTexture(const Value& v) const { set("texture", v); }
/// entity().toString()
/// texto para mostrar: Entity(nombre)
/// Devuelve: texto
template <typename... Mas>
Value toString(Mas&&... mas) const {
    return call("toString", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().translateLocal(Vec3)
/// mueve en sus ejes
template <typename T0 = Value>
Value translateLocal(const T0& vec = {}) const {
    return call("translateLocal", Values{Value(vec)});
}
/// entity.uiPosition: Vec3 posicion de su RectTransform (Vec3)
Value uiPosition() const { return get("uiPosition"); }
void setUiPosition(const Value& v) const { set("uiPosition", v); }
/// entity.uiRotation: giro del RectTransform (grados, sobre el pivote; lo heredan los hijos) (numero)
Value uiRotation() const { return get("uiRotation"); }
void setUiRotation(const Value& v) const { set("uiRotation", v); }
/// entity.uiScale: escala del RectTransform (Vec3: x, y; un numero = uniforme) (Vec3)
Value uiScale() const { return get("uiScale"); }
void setUiScale(const Value& v) const { set("uiScale", v); }
/// entity().uiScreenRect()
/// rectangulo en pantalla (pixeles de la vista, ultimo frame; con giro o escala, la caja que lo contiene): {x, y, width, height} o nil si no se ve
/// Devuelve: objeto
template <typename... Mas>
Value uiScreenRect(Mas&&... mas) const {
    return call("uiScreenRect", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.uiSize: Vec3 tamano de su RectTransform (Vec3)
Value uiSize() const { return get("uiSize"); }
void setUiSize(const Value& v) const { set("uiSize", v); }
/// entity().uvRect()
/// parte de la textura de su UIImage: {x, y, width, height} (0..1)
/// Devuelve: objeto
template <typename... Mas>
Value uvRect(Mas&&... mas) const {
    return call("uvRect", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.value: valor de su Slider o Casilla (Desplegable: la opcion elegida, desde 1) (numero)
Value value() const { return get("value"); }
void setValue(const Value& v) const { set("value", v); }
/// entity().vehicleState()
/// {speed, forwardSpeed, rpm, rpmFraction, gear, gearCount, automatic} o nil
/// Devuelve: objeto
template <typename... Mas>
Value vehicleState(Mas&&... mas) const {
    return call("vehicleState", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.velocity2D: Vec3 de su Rigidbody2D (z = 0) (Vec3)
Value velocity2D() const { return get("velocity2D"); }
void setVelocity2D(const Value& v) const { set("velocity2D", v); }
/// entity.videoDroppedFrames: frames saltados desde que empezo (numero)
Value videoDroppedFrames() const { return get("videoDroppedFrames"); }
/// entity.videoFrame: frame que se ve (escribirlo busca) (numero)
Value videoFrame() const { return get("videoFrame"); }
void setVideoFrame(const Value& v) const { set("videoFrame", v); }
/// entity.videoFrameCount: frames del video (numero)
Value videoFrameCount() const { return get("videoFrameCount"); }
/// entity.videoFrameRate: frames por segundo (numero)
Value videoFrameRate() const { return get("videoFrameRate"); }
/// entity.videoHeight: alto en pixeles (numero)
Value videoHeight() const { return get("videoHeight"); }
/// entity.videoIsLive: es un directo? (bool)
Value videoIsLive() const { return get("videoIsLive"); }
/// entity.videoIsPlaying: esta sonando? (bool)
Value videoIsPlaying() const { return get("videoIsPlaying"); }
/// entity.videoIsPrepared: tiene el primer frame listo? (bool)
Value videoIsPrepared() const { return get("videoIsPrepared"); }
/// entity.videoLength: duracion en segundos (-1 en directo o si aun no se sabe) (numero)
Value videoLength() const { return get("videoLength"); }
/// entity.videoLoop: bucle (bool)
Value videoLoop() const { return get("videoLoop"); }
void setVideoLoop(const Value& v) const { set("videoLoop", v); }
/// entity().videoPause()
/// pausa el video
template <typename... Mas>
Value videoPause(Mas&&... mas) const {
    return call("videoPause", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().videoPlay()
/// reproduce el video (lo prepara si hace falta)
template <typename... Mas>
Value videoPlay(Mas&&... mas) const {
    return call("videoPlay", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.videoPlaybackSpeed: velocidad (0.1..4; fuera de 0.5..2 el audio se calla) (numero)
Value videoPlaybackSpeed() const { return get("videoPlaybackSpeed"); }
void setVideoPlaybackSpeed(const Value& v) const { set("videoPlaybackSpeed", v); }
/// entity().videoPrepare()
/// abre el video y deja el primer frame listo (OnVideoPrepared)
template <typename... Mas>
Value videoPrepare(Mas&&... mas) const {
    return call("videoPrepare", Values{Value(std::forward<Mas>(mas))...});
}
/// entity().videoReadSamples(pista, frames)
/// muestras entrelazadas de la pista (Salida de audio ApiOnly; bloques de 20-50 ms, no es tiempo real)
/// Devuelve: lista de numeros
template <typename T0 = Value, typename T1 = Value>
Value videoReadSamples(const T0& pista = {}, const T1& frames = {}) const {
    return call("videoReadSamples", Values{Value(pista), Value(frames)});
}
/// entity().videoSeek(segundos)
/// salta a ese segundo del video (OnVideoSeekCompleted al llegar)
template <typename T0 = Value>
Value videoSeek(const T0& segundos = {}) const {
    return call("videoSeek", Values{Value(segundos)});
}
/// entity().videoSeekFrame(frame)
/// salta a ese frame (desde 0)
template <typename T0 = Value>
Value videoSeekFrame(const T0& frame = {}) const {
    return call("videoSeekFrame", Values{Value(frame)});
}
/// entity().videoSetClip("Videos/intro.mp4")
/// cambia el clip (ruta en Assets); si estaba sonando, sigue con el nuevo
template <typename T0 = Value>
Value videoSetClip(const T0& texto = {}) const {
    return call("videoSetClip", Values{Value(texto)});
}
/// entity().videoSetTrackMute(pista, true)
/// silencia (o no) una pista de audio (desde 1)
template <typename T0 = Value, typename T1 = Value>
Value videoSetTrackMute(const T0& pista = {}, const T1& activar = {}) const {
    return call("videoSetTrackMute", Values{Value(pista), Value(activar)});
}
/// entity().videoSetTrackTargets(pista, {fuente1, fuente2})
/// objetos con AudioSource por los que suena la pista (Salida de audio AudioSource)
template <typename T0 = Value, typename T1 = Value>
Value videoSetTrackTargets(const T0& pista = {}, const T1& tabla = {}) const {
    return call("videoSetTrackTargets", Values{Value(pista), Value(tabla)});
}
/// entity().videoSetTrackVolume(pista, volumen)
/// volumen de una pista de audio (desde 1)
template <typename T0 = Value, typename T1 = Value>
Value videoSetTrackVolume(const T0& pista = {}, const T1& volumen = {}) const {
    return call("videoSetTrackVolume", Values{Value(pista), Value(volumen)});
}
/// entity().videoSetUrl("https://...")
/// cambia la fuente a una URL (https, o http a este PC)
template <typename T0 = Value>
Value videoSetUrl(const T0& texto = {}) const {
    return call("videoSetUrl", Values{Value(texto)});
}
/// entity.videoState: Idle, Preparing, Prepared, Playing, Paused, Buffering, Ended o Error (texto)
Value videoState() const { return get("videoState"); }
/// entity().videoStepForward(frames)
/// pausa y avanza N frames (1 por defecto)
template <typename T0 = Value>
Value videoStepForward(const T0& frames = {}) const {
    return call("videoStepForward", Values{Value(frames)});
}
/// entity().videoStop()
/// para el video y suelta el decodificador (vuelve al principio)
template <typename... Mas>
Value videoStop(Mas&&... mas) const {
    return call("videoStop", Values{Value(std::forward<Mas>(mas))...});
}
/// entity.videoTexture: id de la textura del video (para otras llamadas de la API; -1 si no hay) (numero)
Value videoTexture() const { return get("videoTexture"); }
/// entity.videoTime: segundo actual del video (escribirlo busca) (numero)
Value videoTime() const { return get("videoTime"); }
void setVideoTime(const Value& v) const { set("videoTime", v); }
/// entity.videoVolume: volumen general del video (numero)
Value videoVolume() const { return get("videoVolume"); }
void setVideoVolume(const Value& v) const { set("videoVolume", v); }
/// entity.videoWidth: ancho en pixeles (numero)
Value videoWidth() const { return get("videoWidth"); }
/// entity().worldToCell(posicion)
/// Tilemap: celda (x, y) de un punto del mundo
/// Devuelve: lista: x, y
template <typename T0 = Value>
Value worldToCell(const T0& posicion = {}) const {
    return call("worldToCell", Values{Value(posicion)});
}
