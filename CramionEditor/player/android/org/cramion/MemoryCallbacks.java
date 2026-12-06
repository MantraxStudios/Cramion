// Avisos de memoria del sistema (onTrimMemory / onLowMemory) al momento para
// la NativeActivity, que no los recibe (son de Java y el APK no lleva codigo:
// hasCode="false"). AndroidSupport.cpp carga esta clase ya compilada (dex
// incrustado en libmain.so, AndroidMemoryDex.inc) con InMemoryDexClassLoader
// (API 26), registra sus metodos nativos y la apunta con
// Context.registerComponentCallbacks. Llega en el hilo principal de Java: lo
// nativo solo guarda el nivel (memory::notifyTrimMemory, un atomico).
//
// Para rehacer el .inc tras cambiar este archivo: build_dex.sh (javac + d8).
package org.cramion;

import android.content.ComponentCallbacks2;
import android.content.res.Configuration;

public final class MemoryCallbacks implements ComponentCallbacks2 {
    private static native void nativeTrimMemory(int level);

    private static native void nativeLowMemory();

    @Override
    public void onTrimMemory(int level) {
        nativeTrimMemory(level);
    }

    @Override
    public void onLowMemory() {
        nativeLowMemory();
    }

    @Override
    public void onConfigurationChanged(Configuration configuration) {
    }
}
