"""Convierte los datos de Unity al formato del motor (engine/data/FORMAT.md).

    unity      lee UnityFS y SerializedFile, los formatos del original
    schema     describe los campos de cada tipo y cambia el orden de bytes de los objetos
    typetree   la descripción de los tipos que no la traen en los datos
    media      texturas y audio
    mub        escribe los archivos .mub
    bake       lo hace todo, archivo a archivo
    reader     lee .mub y .mue; no usa nada de lo demás
"""
