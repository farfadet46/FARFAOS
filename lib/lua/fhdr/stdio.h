/* lauxlib.h n'a besoin du seul type FILE (luaL_Stream) : pas de stdio dans FarfaOS */
#ifndef FARFA_FHDR_STDIO
#define FARFA_FHDR_STDIO
typedef struct lc_file FILE;
#endif
