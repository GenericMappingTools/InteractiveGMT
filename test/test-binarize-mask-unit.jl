# Image > Binarize Image on an image that IS ALREADY A MASK (a Bool image from `_commit_mask!`, or a
# two-state 8-bit one such as NSWING's 0/1). The dialog used to refuse a Bool image outright ("8- or
# 16-bit images only") and, on a 0/1 UInt8, Otsu put the level at 0 and turned the whole mask white.
# Now it opens ON the mask: the mask is the current mask, and Revert / Clean white dust / Fill holes
# work on it (and the preview is built from it).

@testitem "Binarize: a mask opens as the current mask; Revert, dust and holes work on it" tags=[:unit, :binarize] begin
	IG = InteractiveGMT; GMT = IG.GMT
	# 40 x 50: a 21 x 31 block (651 px) with a 3 x 3 hole, plus one stray pixel
	m = falses(40, 50); m[10:30, 10:40] .= true; m[15:17, 15:17] .= false; m[2, 2] = true
	nblock = 21 * 31
	for I in (GMT.mat2img(Matrix{Bool}(m), x = [0, 50], y = [0, 40]),
	          GMT.mat2img(UInt8.(m), x = [0, 50], y = [0, 40]))              # Bool and a 0/1 UInt8
		@test eltype(I.image) == Bool || IG._is_mask_image(I)
		st = IG._bin_mask_state(C_NULL, "m", I)
		@test eltype(st.mask.image) == UInt8
		@test count(!=(0), st.mask.image) == count(m)                        # the mask itself, not a threshold
		IG._bin_setmask!(st, IG._bin_mask(st.mask, GMT.imfill(st.mask.image .!= 0; conn = 4)))   # Fill holes
		@test count(!=(0), st.mask.image) == nblock + 1
		IG._bin_cleandust!(st, 15)                                           # Clean white dust
		@test count(!=(0), st.mask.image) == nblock
		IG._bin_setmask!(st, GMT.imcomplement(st.mask))                      # Revert
		@test count(!=(0), st.mask.image) == length(m) - nblock
		buf, w, h = IG._bin_preview_buf(st.mask)                             # what the preview shows
		@test length(buf) == w * h && count(==(0xff), buf) == length(m) - nblock
	end
end
