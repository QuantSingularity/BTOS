#include <memory>

#include "btos/engine.hpp"
#include "btos/opt/experiment_store.hpp"

int main() {
    // The experiment store pulls in SQLite, so this also checks the link line.
    auto store = btos::open_experiment_store("consumer.sqlite");
    btos::Engine engine;
    return store && !store->get("missing") ? 0 : 1;
}
