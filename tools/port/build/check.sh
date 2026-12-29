#!/usr/bin/env bash
# Para el doctor: dice «listo» si la distribución ve el repositorio, y los KB libres donde se trabaja en Linux.
[ -d "$MUSE_ROOT/tools/port" ] || { echo "la distribución no ve $MUSE_ROOT: activa automount en /etc/wsl.conf"; exit 1; }
place="$MUSE_LINUX_WORK"; while [ ! -d "$place" ]; do place="$(dirname "$place")"; done
echo "listo"
df -Pk "$place" | awk 'NR == 2 { print $4 }'
