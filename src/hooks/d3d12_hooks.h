#pragma once

namespace hooks {

// Intercepte la création du device et de la swap chain par le module principal.
// Observation seule : chaque appel est transmis tel quel, puis journalisé.
void install_d3d12_hooks();

}  // namespace hooks
