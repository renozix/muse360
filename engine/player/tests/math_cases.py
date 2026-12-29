# Valores de referencia para player_test.cpp: los calcula en doble precisión por otro camino que math.cpp (matrices elementales y
# eliminación de Gauss en vez de las fórmulas cerradas) y los deja en math_cases.gen.h. Entradas al azar con semilla fija.
import math, os, random

R = random.Random(20260101)
def mul(a, b): return [[sum(a[i][k] * b[k][j] for k in range(len(b))) for j in range(len(b[0]))] for i in range(len(a))]
def rot(axis, t):
    c, s = math.cos(t), math.sin(t)
    return {'x': [[1, 0, 0], [0, c, -s], [0, s, c]], 'y': [[c, 0, s], [0, 1, 0], [-s, 0, c]], 'z': [[c, -s, 0], [s, c, 0], [0, 0, 1]]}[axis]
def euler(e): return mul(rot('y', e[1]), mul(rot('x', e[0]), rot('z', e[2])))          # primero Z, luego X, luego Y
def norm(v): n = math.sqrt(sum(x * x for x in v)); return [x / n for x in v]
def rodrigues(v, t):                                                                     # rotación por eje y ángulo
    x, y, z = norm(v); k = [[0, -z, y], [z, 0, -x], [-y, x, 0]]; k2 = mul(k, k); i = [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
    return [[i[a][b] + math.sin(t) * k[a][b] + (1 - math.cos(t)) * k2[a][b] for b in range(3)] for a in range(3)]
def matrix_of(q):                                                                        # por producto de Hamilton sobre los ejes
    def h(a, b): return [a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1], a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0], a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3], a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2]]
    c = [-q[0], -q[1], -q[2], q[3]]; cols = [h(h(q, e), c)[:3] for e in ([1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0])]
    return [[cols[j][i] for j in range(3)] for i in range(3)]
def trs(p, m, s): return [[m[i][j] * s[j] for j in range(3)] + [p[i]] for i in range(3)] + [[0, 0, 0, 1]]
def inverse(m):
    n = len(m); a = [list(r) + [float(i == j) for j in range(n)] for i, r in enumerate(m)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(a[r][c])); a[c], a[p] = a[p], a[c]; d = a[c][c]; a[c] = [x / d for x in a[c]]
        for r in range(n):
            if r != c: f = a[r][c]; a[r] = [x - f * y for x, y in zip(a[r], a[c])]
    return [r[n:] for r in a]
def cols(m): return [m[i][j] for j in range(len(m[0])) for i in range(len(m))]
def f32(x):
    import struct; return struct.unpack('f', struct.pack('f', x))[0]
def u(a, b): return f32(R.uniform(a, b))
def power(q, w, t):                                                                      # interpolación por ángulo: a * (a^-1 b)^t
    d = sum(x * y for x, y in zip(q, w)); w = [-x for x in w] if d < 0 else w; d = min(1, abs(d)); o = math.acos(d)
    if o < 1e-9: return q
    # componente de w perpendicular a q
    p = norm([y - x * d for x, y in zip(q, w)]); return [x * math.cos(o * t) + y * math.sin(o * t) for x, y in zip(q, p)]
def bezier(k, t):                                                                        # curva con pesos, por bisección
    x0, y0, m0, w0, x1, y1, m1, w1 = k; dx = x1 - x0; a, b = 0., 1.; T = (t - x0) / dx
    for _ in range(100):
        s = (a + b) / 2; x = 3*(1-s)**2*s*w0 + 3*(1-s)*s*s*(1-w1) + s**3
        if x < T: a = s
        else: b = s
    s = (a + b) / 2; p0 = y0 + w0*m0*dx; p1 = y1 - w1*m1*dx
    return (1-s)**3*y0 + 3*(1-s)**2*s*p0 + 3*(1-s)*s*s*p1 + s**3*y1
rows = []
for i in range(40):
    e = [u(-1.4, 1.4), u(-3, 3), u(-3, 3)]; p = [u(-5, 5) for _ in range(3)]; s = [u(.3, 2) for _ in range(3)]; ax = [u(-1, 1) for _ in range(3)]; an = u(-3, 3); v = [u(-2, 2) for _ in range(3)]
    m = euler(e); a = trs(p, m, s); b = trs(v, rodrigues(ax, an), s[::-1]); ab = mul(a, b)
    q0 = [f32(x) for x in norm([u(-1, 1) for _ in range(4)])]; q1 = [f32(x) for x in norm([u(-1, 1) for _ in range(4)])]; t = u(0, 1)
    fw = norm(v); up = norm(ax); x = norm([up[1]*fw[2]-up[2]*fw[1], up[2]*fw[0]-up[0]*fw[2], up[0]*fw[1]-up[1]*fw[0]]); y = [fw[1]*x[2]-fw[2]*x[1], fw[2]*x[0]-fw[0]*x[2], fw[0]*x[1]-fw[1]*x[0]]
    look = [[x[r], y[r], fw[r]] for r in range(3)]
    ka = [0., u(-1, 1), u(-2, 2), u(.05, .95), 1.5, u(-1, 1), u(-2, 2), u(.05, .95)]; tc = u(0, 1.5)
    third = ka[:3] + [1/3.] + ka[4:7] + [1/3.]
    rows.append(e + p + s + ax + [an] + v + q0 + q1 + [t] + ka + [tc]
        + cols(m) + cols(a) + cols(ab) + cols(inverse(a)) + cols(inverse(ab)) + [sum(a[r][k] * (v + [1])[k] for k in range(4)) for r in range(3)] + [sum(m[r][k] * v[k] for k in range(3)) for r in range(3)]
        + cols(rodrigues(ax, an)) + cols(mul(matrix_of(q0), matrix_of(q1))) + cols(matrix_of(norm(power(q0, q1, t)))) + cols(look) + [bezier(third, tc), bezier(ka, tc)])
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'math_cases.gen.h')
with open(out, 'w', encoding='utf8', newline='\n') as f:
    f.write('// Generado por math_cases.py. No se edita a mano.\n#pragma once\nstatic const int calculo_columnas = %d;\nstatic const float calculo[%d][%d] = {\n' % (len(rows[0]), len(rows), len(rows[0])))
    for r in rows: f.write('\t{ ' + ', '.join((lambda s: s if '.' in s or 'e' in s else s + '.0')('%.9g' % x) + 'f' for x in r) + ' },\n')
    f.write('};\n')
print(len(rows), len(rows[0]))
