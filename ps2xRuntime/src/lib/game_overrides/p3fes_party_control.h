#pragma once

#include <cstdint>

class PS2Runtime;

// Direct Commands: the player chooses for his friends in a fight too, as in the later Persona games. The original has no such
// thing. After the idea of the "Direct Commands" mod by Alexankitty (and the older code by TGE); written anew for the port.
// It is one more tactic (number 11) in the game's own list, so that everything else about tactics stays as it is.
namespace p3fes_party_control
{
bool install(PS2Runtime &runtime);
bool enabled();
void setEnabled(bool on); // also kept for the next start
void logCounters();
}
