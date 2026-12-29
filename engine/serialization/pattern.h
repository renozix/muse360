// Comparador de los patrones sencillos que usa el juego con los nombres de sus bundles: letras, ".", "*", "+", "^", "$" y "\" delante de
// un signo. Da lo mismo que Regex.IsMatch; lo demás no es sencillo y sigue por Regex.
#pragma once
#include <stdint.h>

namespace muse_fast
{
inline bool plain(uint16_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '/' || c == ' ' || c == '@' || c == '%' || c == '&' || c == '=' || c == ',' || c == ':' || c == ';' || c == '~' || c == '\'' || c == '"' || c == '!' || c == '<' || c == '>'; }
inline bool sign(uint16_t c) { return c == '.' || c == '*' || c == '+' || c == '^' || c == '$' || c == '\\' || c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}' || c == '|' || c == '?' || c == '#'; }

// "^" solo vale al principio y "$" solo al final; "*" y "+" piden algo delante y no se repiten.
inline bool simple(const uint16_t* p, int32_t n)
{
	bool atom = false;
	for (int32_t i = 0; i < n; i++)
	{
		if (p[i] == '\\') { if (++i >= n || !sign(p[i])) return false; atom = true; }
		else if (p[i] == '*' || p[i] == '+') { if (!atom) return false; atom = false; }
		else if (p[i] == '^') { if (i != 0) return false; }
		else if (p[i] == '$') { if (i != n - 1) return false; }
		else if (p[i] == '.' || plain(p[i])) atom = true;
		else return false;
	}
	return true;
}

inline bool here(const uint16_t* p, const uint16_t* pe, const uint16_t* t, const uint16_t* te)
{
	while (p < pe)
	{
		if (*p == '$') return t == te || (t + 1 == te && *t == '\n');
		const bool any = *p == '.';
		if (*p == '\\') p++;
		const uint16_t c = *p++;
		const bool many = p < pe && (*p == '*' || *p == '+');
		if (!many) { if (t >= te || !(any ? *t != '\n' : *t == c)) return false; t++; continue; }
		const uint16_t* last = t;
		while (last < te && (any ? *last != '\n' : *last == c)) last++;
		const uint16_t* first = *p++ == '+' ? t + 1 : t;
		for (; last >= first; last--) if (here(p, pe, last, te)) return true;
		return false;
	}
	return true;
}
inline bool match(const uint16_t* p, int32_t pn, const uint16_t* t, int32_t tn)
{
	if (pn != 0 && *p == '^') return here(p + 1, p + pn, t, t + tn);
	for (int32_t i = 0; i <= tn; i++) if (here(p, p + pn, t + i, t + tn)) return true;
	return false;
}
}
