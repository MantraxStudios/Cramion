# Carpetas de los generadores de la plantilla "auto". Los originales (el modelo,
# las fotos de Poly Haven y las letras: ver FUENTES.txt) y los ficheros de paso
# se quedan fuera del repositorio; se cambian con estas dos variables de entorno.
import os
from pathlib import Path

_AQUI = Path(__file__).resolve().parent
AQUI = _AQUI.as_posix() + '/'
ASSETS = (_AQUI.parents[1] / 'assets' / 'plantillas' / 'auto').as_posix() + '/'
DESCARGAS = Path(os.environ.get('AUTO_DESCARGAS', _AQUI / 'descargas')).as_posix() + '/'
TRABAJO = Path(os.environ.get('AUTO_TRABAJO', _AQUI / 'trabajo')).as_posix() + '/'
LETRA = DESCARGAS + 'fuentes/Michroma-Regular.ttf'
