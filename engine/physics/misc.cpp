// Llamadas sueltas sin dueño cuyo cero cambiaría algo (out/sustitutos.txt).
#include "muse_base.h"
#include "muse_icalls.gen.h"

// La consola no tiene portapapeles del sistema: vale el del propio programa, que es lo que se vuelve a leer. Nunca da nulo.
static char* copied;
Il2CppString* muse_GUIUtility_get_systemCopyBuffer() { return muse_string_new(copied ? copied : ""); }
void muse_GUIUtility_set_systemCopyBuffer(Il2CppString* value)
{
	char* text = muse_string_dup(value, MUSE_MEM_MISC);
	muse_free(copied);
	copied = text;
}
// Divide el tamaño de la pantalla en GUILayoutUtility.Layout: con cero saldría infinito.
float muse_GUIUtility_get_pixelsPerPoint() { return 1; }
