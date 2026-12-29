# Compila los archivos de SRC (relativos a src/) en obj/, con dependencias de cabeceras. FLAGS es un archivo de opciones: si cambia, se repite todo.
all: $(SRC:%=obj/%.o)
obj/%.o: src/% $(FLAGS) $(RUNTIME)/cc.sh $(RUNTIME)/dot64.sed
	@mkdir -p $(dir $@)
	@bash $(RUNTIME)/cc.sh g++ $@ @$(FLAGS) -MMD -MP -MF $@.d -MT $@ $< 2> $@.log || { grep -E 'error|warning' $@.log | head -20; echo "no compila $*"; exit 1; }
	@grep -E 'warning' $@.log | head -10 || true
-include $(SRC:%=obj/%.o.d)
