/* 0x00166230 — helper para Crashbreaker: compueba si el vehículo cumple las condiciones
 * para activar el crashbreaker (velocidad, impacto, etc.).
 * Firmado: uint32_t fn_00166230(float param1, float param2, uint32_t vehicle_idx)
 * Devuelve 1 (true) si se puede activar, 0 (false) en caso contrario. */
#include "decomp/decomp.h"

uint32_t fn_00166230(float p1, float p2, uint32_t vehicle_idx)
{
    (void)p1; (void)p2; (void)vehicle_idx;
    /* Por defecto permitimos el crashbreaker (el juego original decide en fn_001B2A90
     * basándose en score, tiempo, etc.). Esta función en el original hacía checks
     * adicionales de física; devolvemos 1 para no bloquear. */
    return 1;
}
