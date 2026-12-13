// Ce qu'on sait d'un pipeline, gardé par chaque fil : les dessins le demandent des milliers de fois par image, et le
// tableau partagé coûte un verrou et une recherche. `version` change à chaque modification du tableau partagé, après
// coup : une réponse gardée avec une ancienne version est redemandée.
#pragma once

#include <cstddef>
#include <cstdint>

template <class Value>
class PipelineMemo {
public:
    // `look` n'est appelé que si la réponse n'est pas connue. `version` : lue avant, jamais 0. La référence vaut
    // jusqu'au prochain appel.
    template <class Look>
    const Value& get(const void* pipeline, unsigned version, const Look& look) {
        Entry& entry = entries_[(reinterpret_cast<uintptr_t>(pipeline) * 0x9E3779B97F4A7C15ull) >> 56];
        if (entry.pipeline != pipeline || entry.version != version) {
            entry.value = look(pipeline);
            entry.pipeline = pipeline;
            entry.version = version;
        }
        return entry.value;
    }

private:
    struct Entry {
        const void* pipeline = nullptr;
        unsigned version = 0;
        Value value{};
    };
    Entry entries_[256];
};

// Celui du fil en cours, créé au premier appel et jamais libéré : peu de fils enregistrent des dessins, et un simple
// pointeur évite le contrôle d'initialisation à chaque accès. `Tag` sépare deux usages du même type.
template <class Value, class Tag>
PipelineMemo<Value>& thread_memo() {
    static thread_local PipelineMemo<Value>* memo = nullptr;
    if (!memo) memo = new PipelineMemo<Value>;
    return *memo;
}
