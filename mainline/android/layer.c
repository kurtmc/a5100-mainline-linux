/* SurfaceFlinger's Layer::getColorTransform() for a processor without NEON: the colour matrix of a layer times those of all layers that it is in.
 * It is called for each layer and picture and was most of the NEON code that SurfaceFlinger ran while something scrolled. Nearly every layer has the matrix that changes nothing, and then the answer is that of the
 * layer around it. The result can have -0 instead of 0, and it is not NaN when a matrix around has infinite numbers. tools/android_layer.py puts this into the place of the old function, the numbers are for LineageOS 20. */
typedef unsigned u32;
enum { MATRIX = 0x490, AROUND = 0x1a84, ASK = 0x88 };	/* in a layer: its matrix, its wp<Layer>; in the table of its virtual functions: this function */

int hold(void *counts, void *who);	/* RefBase::weakref_type::attemptIncStrong */
void let_go(void *object, void *who);	/* RefBase::decStrong */

#pragma STDC FP_CONTRACT OFF
__attribute__((section(".layer"))) void colours(float to[16], char *layer)
{
	const u32 *own = (const u32 *)(layer + MATRIX);
	void **around = (void **)(layer + AROUND), *parent = *around;
	u32 other = 0;
	float p[16], sum;

	if (!parent || !hold(around[1], &parent)) {
		for (int k = 0; k < 16; k++) ((u32 *)to)[k] = own[k];
		return;
	}
	for (int k = 0; k < 16; k++) other |= own[k] ^ (k % 5 ? 0 : 0x3f800000);
	(*(void (***)(float *, void *))parent)[ASK / 4](other ? p : to, parent);
	if (other)
		for (int column = 0; column < 16; column += 4)
			for (int row = 0; row < 4; row++) {
				const float *m = (const float *)own + column;
				sum = p[row] * m[0]; sum += p[row + 4] * m[1]; sum += p[row + 8] * m[2]; sum += p[row + 12] * m[3];
				to[column + row] = sum;
			}
	let_go((char *)parent + (*(int **)parent)[-3], &parent);
}
