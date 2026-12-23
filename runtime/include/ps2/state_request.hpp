#pragma once

namespace ps2 {

// Queue a state operation from the UI thread. It runs after generated code has
// unwound, on the emulation thread. Only one request may be outstanding.
// The completion callback also runs on the emulation thread.
// [Projeto N] Le de novo o arquivo do memory card (copia restaurada). So na thread da emulacao.
void reload_memory_card();
bool request_state_operation(bool loading, const char *path, void (*complete)(bool loading, bool success));

}
