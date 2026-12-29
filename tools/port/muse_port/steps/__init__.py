"""Los pasos, en orden. Cada uno es un módulo con:

    TITLE            qué hace, en una línea
    NEEDS            pasos de los que depende
    sources(ctx)     archivos y textos de los que sale el resultado, además de esos pasos
    outputs(ctx)     archivos o carpetas que tienen que existir al acabar
    run(ctx)         lo hace desde cero o completa lo que falte; lanza PortError si algo no es lo esperado
    doctor(ctx)      opcional: lista de (nombre, bien, detalle) con lo que necesita del equipo
"""
ORDER = ["copy", "bake", "content", "link", "convert", "boundary", "metadata", "shaders", "runtime", "compile", "engine", "fold", "package"]
