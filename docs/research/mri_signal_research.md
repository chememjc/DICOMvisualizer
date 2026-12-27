# Tissue signal research for the lumbar spine MRI tissue classifier

## 1. Purpose

This document supports the multi-channel range ("box") tissue classifier and
3D viewer for the lumbar spine MRI dataset. It (a) collects published
relaxation times for the tissues that appear in a lumbar spine field of view,
(b) predicts the relative signal of each tissue on our four sequences from the
standard signal equations, (c) tabulates qualitative signal behaviour and
pathology patterns, (d) reviews MR intensity normalization methods and picks
one, and (e) derives the default class ranges stored in
`config/presets/mr_spine.json` (the `mr_spine` preset; the former `config/tissues_default.json` is identical).

Evidence status. Search snippets were available for most sources but the PMC
full-text tables could not be fetched (the site returned a browser check page).
Every numeric input is therefore tagged:

- [S] value seen in a search-result excerpt of the cited source;
- [R] value recalled from the cited literature, full text not re-opened in this
  session (treat as +-15 percent and re-verify before publication);
- [A] engineering assumption by the author, no direct citation (flagged where
  used; mostly nerve roots, bowel, ligament and degenerated disc T1).

The classifier ranges are deliberately wide and are meant to be tuned in the
viewer on real data; the model below gives centres, not tight limits.

### Glossary (terms defined at first use)

- **MRI signal, arbitrary units**: scanner output is not calibrated, so only
  ratios between tissues in the same image are meaningful.
- **T1 (longitudinal relaxation time)**: time constant (ms) for magnetization to
  regrow along the main field after excitation. Short T1 (fat) = bright on
  T1-weighted images.
- **T2 (transverse relaxation time)**: time constant (ms) for signal decay
  after excitation due to spin-spin interactions. Long T2 (water, CSF) = bright
  on T2-weighted images.
- **Proton density (PD)**: relative concentration of mobile hydrogen nuclei;
  water-like fluid is about 1.0, solid-like tissue lower.
- **TR (repetition time)**: time between successive excitation cycles.
- **TE (echo time)**: time from excitation to the echo that is sampled.
- **TI (inversion time)**: in inversion recovery, the delay between the 180
  degree inversion pulse and the 90 degree excitation.
- **SE / FSE (fast or turbo spin echo)**: a spin echo sequence where several
  refocusing pulses follow one excitation; the number of echoes per excitation
  is the **echo train length (ETL)**.
- **STIR (short tau inversion recovery)**: inversion recovery sequence whose TI
  is chosen near 0.69 x T1 of fat so fat signal passes through zero at the time
  of excitation; fluid and edema stay bright.
- **J-coupling**: scalar spin-spin coupling between neighbouring protons on
  lipid chains. Closely spaced refocusing pulses in FSE suppress its
  dephasing effect, which lengthens the apparent T2 of fat; this is why fat is
  bright on T2 FSE.
- **Variable flip angle (VFA)**: refocusing pulses of reduced and changing
  flip angle in a long echo train (GE "CUBE") to keep signal from decaying too
  fast; mixes stimulated echoes into the signal.
- **Partial volume**: a voxel containing more than one tissue reports a
  weighted mix of their signals.
- **Bias field**: smooth low-frequency intensity inhomogeneity from coil
  sensitivity and B1 effects; removed by N4-type correction.
- **Flow void**: dark signal from rapidly flowing blood or CSF that leaves the
  slice or loses phase coherence between excitation and readout.
- **Rician noise floor**: magnitude MR images have non-zero mean background
  noise, so very dark tissue never reads exactly zero.

## 2. Sequence parameters

| ID | Sequence | Key parameters | Contrast type |
|----|----------|----------------|---------------|
| 1 | Sag T1 FSE | TR 643 ms, TE 18 ms, ETL 3 | T1-weighted |
| 2 | Sag STIR FSE | TR 5648 ms, TE 71 ms, TI 160 ms | T2-weighted, fat nulled |
| 3 | 3D Sag T2 CUBE (VFA 3D FSE) | TR 1328 ms, effective TE 114 ms, ETL 72, 0.52 x 0.52 x 1.0 mm (0.5 mm spacing) | T2-weighted, fat bright |
| 4 | Ax T1 FSE | TR 495 ms, TE 16 ms | T1-weighted, used for muscle/fat context |

Field strength 1.5 T (GE Signa Voyager), non-contrast. Notes on contrast:

- TI 160 ms nulls tissue with T1 ln2-based null TI = 0.69 x T1 [11]; that is a
  fat T1 of about 232 ms. MRIquestions quotes fat T1 of about 250-260 ms and
  practical TI of 160-180 ms at 1.5 T [11], so fat is near but not exactly at
  the null; small residual (possibly inverted, since magnitude images take the
  absolute value) fat signal is expected. With T1 = 270 ms the model gives
  |1 - 2 exp(-160/270)| = 0.105 of full amplitude.
- TR 1328 ms is short for a T2 CUBE. With CSF T1 near 4000 ms, CSF is
  T1-saturated: (1 - exp(-1328/4000)) = 0.28. CSF remains the brightest
  common tissue because of its PD and long T2, but the CSF-to-fat ratio is
  compressed compared with a TR 3000+ ms sequence (see Section 5).
- In FSE the effective TE is the time at which the k-space center is
  acquired. For CUBE, low flip angle refocusing slows apparent T2 decay and
  mixes stimulated echoes, so the contrast does not equal a single-echo
  TE 114 ms image [12]. Short-T2 tissue (muscle, annulus) is somewhat brighter
  and long-T2 tissue slightly less bright than a pure-exponential model
  predicts. Treat model T2-channel ratios as a first approximation.

## 3. Relaxation times and proton density

Values are approximate means; in-vivo literature varies widely (for example
the 3 T review by Bojorquez et al. notes white matter T1 spanning 699-1735 ms
and fat T2 spanning 41-371 ms across studies [3]). All "1.5 T" values are the
inputs to the signal model of Section 4. T2 for fat uses an FSE apparent value
because of J-coupling suppression (conventional SE value in brackets).

| Tissue | T1 1.5 T (ms) | T2 1.5 T (ms) | PD (rel. to water=1) | 3 T comparison | Source / tag |
|--------|---------------|----------------|----------------------|----------------|--------------|
| CSF | 4000 (measured spinal CSF about 4270) | 1500 (about 1580) | 1.0 | T1 about 4000+, T2 about 1500 | [6][7] [S] |
| Spinal cord / conus | 780 | 100 | 0.70 | T1 about 1000-1100 | cord 780/102 at 1.5 T [6][S]; PD [A] |
| Cauda equina roots | 900 | 75 | 0.70 | not available | [A] by analogy to cord/peripheral nerve; no direct citation |
| Nucleus pulposus, healthy | 1300 | 110 (range 85-130 younger) | 0.85 | T2 about 100-116 ms | T2 central disc grade II 108 ms at 1.5 T, 132 ms (20s) to 86 ms (60s) [8][S]; 3 T NP 101-116 ms [9][S]; T1 [A] |
| Nucleus pulposus, degenerated | 900 | 50 (grade IV 53 ms) | 0.65 | NP herniated/degenerated about 51 ms (3 T) [9][S] | [8][9][S]; T1 [A] |
| Annulus fibrosus | 900 | 45 | 0.70 | mean AF T2 47.7 ms at 3 T [9][S] | [9][S]; T1 [A] |
| Vertebral marrow, fatty (yellow, older adult) | 380 | 55 (FSE apparent 70) | 0.80 | T1 about 365-590 depending on fat fraction | de Bazelaire/Gold ranges [1][2][R]; age/fat fraction effect [15] |
| Vertebral marrow, red | 600 | 50 | 0.70 | T1 about 550-600 | [1][R] |
| Marrow edema | 850 | 90 | 0.85 | n/a | [A], water-like replacement of fat |
| Subcutaneous / epidural fat | 270 (about 288 in [1][2]) | 60 (FSE apparent 120; reports 41-371) | 0.90 | T1 about 370-380; T2 about 130 | [1][2][3][11][R] |
| Skeletal muscle (paraspinal, psoas) | 1010 | 44 | 0.80 | T1 about 900-1410; T2 29-50 | [1][2][5][S][R] |
| Liver | 586 | 46 | 0.80 | T1 818 (about 810), T2 42 (34) | [5][S]; 3 T [1][S] |
| Kidney | 1100 (cortex 966-1140, medulla about 1400) | 85 | 0.85 | cortex T1 1142, T2 76 | 3 T [1][S]; 1.5 T [R] |
| Bowel wall / contents | 900 | 70 | 0.85 | n/a | [A] highly variable |
| Blood, static | 1400 | 250 (oxygenation dependent 100-250) | 0.85 | T1 about 1650-1900 | [R] [3] |
| Blood, flowing | signal void on FSE | | | | flow-dependent |
| Joint effusion, cyst, urine | 3000 | 1000 | 1.0 | similar | synovial fluid in [2][R]; urine/cyst [A] |
| Ligamentum flavum / ALL / PLL | 700 | 20 (range 5-25) | 0.50 | | [A]; short T2 collagen-rich |
| Tendon, cortical bone | 500-1000 | below 1-5 | 0.1-0.2 | | solid-like, no signal at TE of 16 ms or longer [R] |
| Air | n/a | n/a | about 0 | | |

Key quantitative observations behind these values:

1. Fluid vs solid: CSF PD about 1.0, T1 about 4000 ms, T2 about 1500 ms; measured
   spinal CSF values with synthetic MRI were T1 4273 ms, T2 1578 ms [6]; the
   brain reference table in [7] uses 550/90 ms (white matter) and 940/100 ms
   (gray matter) at 1.5 T as typical solid-tissue order of magnitude.
2. Field dependence: T1 rises with field (14-20 percent from 1.5 to 3 T in
   musculoskeletal tissues) and T2 shortens slightly [1][2][S]. Since we are at
   1.5 T, 3 T numbers are shown only for comparison.
3. Disc T2 mapping: at 1.5 T on a GE Signa, mean central disc T2 decreased from
   about 108 ms (Pfirrmann grade II) to 53 ms (grade IV), and with age from
   132 ms (20s) to 86 ms (60s) in grade II discs [8][S]. At 3 T, T2 of normal
   nucleus pulposus was about 101 ms (GRAPPATINI) to 116 ms (multi-echo SE),
   herniated about 51 ms, annulus about 48 ms [9][S]. Disc T2 also varies
   diurnally [S]. Older spines commonly have
   Pfirrmann III-V discs, i.e., T2 about 50-85 ms.
4. Marrow: fat fraction rises with age; at 1.5 T water and fat compartment
   relaxation times correlate strongly with fat fraction [15][S], T1-weighted
   standardized signal increases with age [15][S], and at 3 T water T2 falls
   with age and fat fraction [15][S]. In older adults, lumbar marrow is
   mostly fatty with some red-marrow islands; the pooled T1 of 380 ms is a
   mixture value (about 70 percent fat).
5. Cauda equina and nerve roots: no direct relaxation time was found in the
   searches; the cord value is the best surrogate [A]. At 0.5-1 mm the roots
   (1-2 mm diameter) are heavily partial-volumed with CSF.

## 4. Signal-equation model and computed relative intensities

### 4.1 Equations

- SE/FSE T1w and T2w (ignoring ETL effects):
  S = PD x (1 - exp(-TR/T1)) x exp(-TE/T2)
- STIR (magnitude image):
  S = PD x |1 - 2 exp(-TI/T1) + exp(-TR/T1)| x exp(-TE/T2)
- Fat null: TI = ln(2) x T1 = 0.69 x T1 (about 187 ms for T1 270 ms) [11].
- J-coupling: in FSE with short interecho spacing, the lipid J-modulation is
  suppressed and fat decays with an apparent T2 of 100-150 ms rather than
  60 ms; I use 120 ms for fat in all three T2-dependent channels.
- CUBE: ETL 72 with variable flip angle; effective TE 114 ms is used as the
  single-exponential TE. Real contrast departs from this (Section 2) [12].
- Muscle is the unit reference, because muscle has stable, homogeneous
  intensity near the spine and is present in all FOVs.

### 4.2 Computed table (centres, model)

Absolute model signals (PD x factors) for the two reference tissues:
muscle T1w 0.250, CUBE T2 0.0439, STIR 0.112; CSF T1w 0.147, T2 0.262,
STIR 0.647. Ratios below are tissue / muscle (same channel) and tissue / CSF.
T1w = sequence 1/4, T2 = CUBE, STIR = sequence 2.

| Tissue | T1w/mus | T2/mus | STIR/mus | T1w/CSF | T2/CSF | STIR/CSF |
|--------|--------|--------|----------|--------|--------|----------|
| CSF | 0.59 | 5.97 | 5.77 | 1.00 | 1.000 | 1.000 |
| Spinal cord | 1.31 | 4.17 | 1.93 | 2.24 | 0.699 | 0.334 |
| Nerve root | 1.12 | 2.69 | 1.63 | 1.92 | 0.451 | 0.282 |
| NP healthy | 1.13 | 4.40 | 3.01 | 1.92 | 0.737 | 0.521 |
| NP degenerated | 0.93 | 1.17 | 0.94 | 1.58 | 0.196 | 0.163 |
| Annulus | 0.96 | 0.98 | 0.87 | 1.63 | 0.164 | 0.150 |
| Marrow fatty (older) | 2.02 | 3.47 | 0.81 | 3.44 | 0.581 | 0.140 |
| Marrow red | 1.28 | 1.45 | 0.80 | 2.19 | 0.244 | 0.139 |
| Marrow edema | 1.48 | 4.32 | 2.26 | 2.52 | 0.723 | 0.392 |
| Fat (subcut/epidural) | 2.81 | 7.88 | 0.47 | 4.79 | 1.320 | 0.081 |
| Muscle | 1.00 | 1.00 | 1.00 | 1.71 | 0.168 | 0.173 |
| Liver | 1.44 | 1.37 | 0.80 | 2.46 | 0.230 | 0.138 |
| Kidney | 1.22 | 3.55 | 2.38 | 2.07 | 0.595 | 0.412 |
| Bowel | 1.34 | 2.93 | 1.85 | 2.29 | 0.491 | 0.321 |
| Static blood | 1.16 | 7.53 | 4.38 | 1.99 | 1.261 | 0.758 |
| Joint/cyst fluid | 0.76 | 7.28 | 6.18 | 1.29 | 1.219 | 1.072 |
| Ligament flavum | 0.49 | 0.03 | 0.08 | 0.83 | 0.005 | 0.013 |
| Cortical bone/tendon | 0.00 | 0.00 | 0.00 | 0.00 | 0.000 | 0.000 |

Interpretation:

- On T1 (muscle = 1), fat and fatty marrow are the brightest (2-3), CSF is the
  darkest soft tissue (0.6), and ligament/bone are near zero. The
  fat/muscle ratio of about 2.5-3 gives an easy way to split the T1 histogram.
- On T2 CUBE the model puts fat (7.9) above CSF (6.0) only because TR 1328 ms
  saturates CSF; in practice with measured CSF T1 near 4300 ms and noise
  effects, fat and CSF will be similar. They are separated on T1 (fat bright,
  CSF dark) and on STIR (fat nulled, CSF bright). The model says muscle at TE
  114 ms is only 4 percent of its own T1w signal and about 17 percent of CSF
  signal; it is close to the Rician noise floor in real data, so T2-channel
  muscle ratios are noisy and are the least reliable channel for "dark" class
  boundaries.
- STIR is the cleanest fat discriminator: fat 0.47 of muscle vs fluid/edema
  2-6. The model overestimates residual fat if TI is closer to its null; the
  default fat STIR range allows 0-1.0.
- Water-containing healthy nucleus and edema differ from muscle strongly on T2
  (above 4) and STIR (above 2), but desiccated disc (1.2 on T2) overlaps
  annulus and muscle: the annulus/desiccated disc class needs spatial priors.
- Fatty marrow vs fat on T2: both are bright (3.5 vs 7.9); on STIR both are
  below 1 so STIR cannot separate them; T1 separates weakly (2.0 vs 2.8) and
  only for old fatty marrow vs pure fat. Spatial prior (inside vertebral body)
  is the real discriminator.
- Edema marrow is bright on STIR (about 2.3 x muscle) whereas fatty marrow is
  below 1; this is the best intensity-only discriminator.

Uncertainties: PD and T1/T2 values of [A] tissues propagate directly, T2
decay with VFA is not modelled, the T1w sequences have ETL 3 (minor T2
weighting adds some blur but the model is adequate), and coil bias and
spatially varying B1 are not included. Expect the real histogram peaks to
shift by 20-30 percent from the model.

## 5. Qualitative signal table (relative to muscle)

Legend: H hyper, I iso, h hypo, 0 signal void / very dark, V variable.

| Tissue | T1 FSE | T2 CUBE | STIR | Remark |
|--------|--------|---------|------|--------|
| CSF | h | H (brightest) | H (brightest) | flow pulsation artifact possible in T2 |
| Spinal cord/conus | I to H | H (intermediate) | H | intermediate between CSF and muscle on T2 |
| Cauda equina roots | I | I to H | I to H | thin, surrounded by CSF; partial-volume with CSF |
| Nucleus pulposus healthy | I | H | H | bright central band; intranuclear cleft dark |
| Annulus / desiccated nucleus | I | h to I | I | dark on T2; low vs healthy nucleus |
| Fatty marrow | H | H (FSE) | h to I | STIR nulled like fat |
| Red marrow | I to H | I | I | between fatty marrow and muscle |
| Cortical bone | 0 | 0 | 0 | thin; endplate 0.5-2 mm |
| Ligaments (ligamentum flavum, ALL/PLL) | h | 0 to h | h | thin, partial volume with CSF/fat |
| Tendon | 0 | 0 | 0 | |
| Muscle | I (ref) | I (ref) | I (ref) | |
| Subcutaneous/epidural fat | H | H (FSE) | h (nulled) | |
| Blood static | I to H | H | H | methemoglobin makes T1 bright |
| Blood flowing | 0 | 0 | 0 | flow void |
| Kidney | I to H | H | H | cortex/medulla distinct on T1 |
| Liver | H | I | I | |
| Bowel | V | V | V | gas = 0 |
| Fluid (effusion, cyst, urine) | h | H | H | CSF-like |
| Air | 0 | 0 | 0 | dark everywhere; indistinguishable from bone |

## 6. Pathology signal patterns

| Finding | T1 | T2 | STIR | Notes / source |
|---------|----|----|------|----------------|
| Modic type 1 (edema, inflammation) | h | H | H | T1 low, T2 high, enhances [10] |
| Modic type 2 (fatty conversion) | H | I to H | h to I | high T1, iso-to-high T2 [10] |
| Modic type 3 (sclerosis) | h | h | h | low on all [10] |
| Marrow edema (fracture, infection) | h | H | H | STIR most sensitive |
| Marrow replacement (tumor, metastasis) | h (lower than disc) | H (V) | H | T1 hypointense relative to disc/muscle; sclerotic mets dark on all |
| Hemangioma (typical, fat-rich) | H | H | I to H | T1 and T2 bright; vertical striations; STIR variable |
| Schmorl node | h | H | H | focal endplate defect with disc herniation; may have rim edema |
| Disc desiccation (Pfirrmann II-V) | I | grade I bright (CSF-isointense), II inhomogeneous with dark band, III gray, IV dark and heterogeneous, V black and collapsed [16] | falls like T2 | Pfirrmann [14][16]; T2 about 108 to 53 ms [8] |
| Annular fissure / high-intensity zone (HIZ) | I | H focal in posterior annulus | H | focal bright spot adjacent to dark annulus |
| Tarlov (perineural) cyst | h (CSF-like) | H (CSF-like) | H | follows CSF in all sequences |
| Synovial/facet cyst | V (protein, hemorrhage) | H to V | H to V | low-signal rim; wall may calcify |
| Epidural lipomatosis | H | H (FSE) | h | fat-like |
| Fatty muscle infiltration | I with bright streaks | bright streaks | h | paraspinal muscle texture; fat fraction proxy |

These are qualitative consensus patterns in the cited radiology references
[10][14][16]; the search did not provide a quotable source for STIR behaviour of
each Modic type. Type 1 is expected to be STIR-bright (inflammatory edema).

## 7. Normalization methods

### 7.1 Why normalize

Native signal is arbitrary and varies with coil loading, receive gain, bias
field, and sequence timing. A classifier with fixed ranges needs a mapping from
raw to normalized values that is automatic, reproducible, and anchored to a
tissue present in every case.

### 7.2 Methods in the literature

| Method | Principle | Applicability here |
|--------|-----------|--------------------|
| Nyul-Udupa histogram standardization | piecewise linear mapping of histogram landmarks (percentiles, modes) to a template learned from a training set [13] | needs a training set of many scans; good once more cases exist; sensitive to pathology/FOV changes ("false erosion", [13][S]) |
| WhiteStripe | z-score using normal-appearing white matter mode [17] | brain-specific; the same idea (find a reference-tissue mode) is adapted below with muscle |
| Z-score (whole mask) | (I - mean)/sd within a mask [13][S] | fat-heavy FOV shifts mean/sd; not robust |
| RAVEL | removes residual technical variation [13][S] | needs a population |
| Reference-tissue ratio | I / median(reference tissue) | simplest; widely used for disc/CSF signal intensity ratios, e.g., nucleus signal relative to CSF signal for degeneration grading [16][S]; muscle-based ratios used as fat fraction proxies |
| Bias-field correction (N4) | multiplicative smooth field removal | prerequisite for all |

Standard review of early methods: Shah et al. 2011, with recommendations for
reference-tissue and histogram based schemes [13]. Disc degeneration is
commonly quantified from signal intensity ratios between nucleus and CSF or
nucleus and a reference tissue [16], supporting the use of ratios for
classification.

### 7.3 Chosen method: muscle ratio with CSF cross-check

Per channel c in {T1, T2, STIR}, with images resampled to a common grid
(the 3D CUBE grid, 0.5 mm spacing; T1/STIR/axial T1 are resampled via the
DICOM patient coordinates; no registration is assumed beyond that):

1. Bias correction: N4-type (3 levels, 50x4 iterations, shrink 2) on each channel using the
   body mask. If unavailable, use a large-sigma (about 30 mm) Gaussian
   homomorphic estimate.
2. Body mask: smooth with sigma 1 mm, threshold at Otsu of the T1 image,
   remove the largest background component, fill holes. Noise floor
   N0 = median of the lowest 20 percent outside the mask.
3. Find muscle on T1 (reference channel):
   - Histogram of bias-corrected T1 inside body mask (256 bins on
     [P1, P99.5], light smoothing).
   - Locate the two dominant high-intensity peaks: the brightest mode with
     at least 15 percent of the maximum count is fat (F). Candidate muscle
     modes are peaks with center between 0.25 F and 0.65 F; choose the one
     with the largest count (model: muscle/fat T1 ratio is 1/2.8 = 0.36).
   - Restrict to a mask of voxels within +-15 percent of that mode.
   - Spatial refinement: keep connected components (6-connectivity) that
     lie posterior to the spinal canal (posterior-most 40 percent of the body
     mask along the anterior-posterior axis, outside +-1 cm of the midline gap
     only if the axial T1 is available), then take the largest component
     (paraspinal muscle). Fallback: the largest component of the whole mask.
4. Reference values: M_T1 = median(T1 within the muscle mask); M_T2 and
   M_STIR = median of the respective channels within the same mask after two
   rounds of trimming at 1.5 x MAD, because fat contamination and the
   Rician noise floor bias the means. Subtract the noise floor N0 of the
   channel before dividing (I' = max(I - N0, 0)).
5. Normalize: n_c(x) = I_c(x) / M_c. The classifier therefore works in muscle
   units (muscle = 1.0 in every channel).
6. QC (log and display, never alter): R_csf = P99 of T2 inside the canal
   mask (or overall high-intensity mode) divided by M_T2; expected 4-30.
   Fat/muscle on T1 expected 2-3.5. If either QC range is violated, flag the
   case for manual re-selection of the reference ROI in the viewer.
7. Optional second stage when a cohort exists: Nyul-Udupa landmarks
   (P1, P25, mode muscle, mode fat, P99) can be added to harmonize between
   subjects; not needed for a single case.

The T2 reference is the weakest (muscle is near the noise floor), so the
viewer allows switching the T2 reference to R_csf: n_T2 = I / (CSF P99) x
(the CSF/muscle ratio of 6.0), which keeps the same default ranges but is
less noisy.

## 8. Classifier design and default ranges

### 8.1 Design

Each class has a [lo, hi] range in muscle-normalized units for each of three
channels (T2, T1, STIR); null means unconstrained. A voxel satisfies a class if
all constrained channels are within range. Multiple matches are resolved by
the highest priority. An optional spatial hint (inside_canal, inside_disc,
inside_vertebral_body, outside_spine, outside_body) is applied as a mask
by the viewer when a mask is available; with no masks all classes fall back to
pure intensity.

Priority principle: structure-specific and bright-fluid classes win over
generic ones; "low signal" and background are lowest because everything dark
satisfies them.

### 8.2 Class ranges and derivations (muscle = 1.0)

Model centres come from Section 4; each range spans about 0.55-1.6 times the
centre to allow +-30 percent real variability plus bias residual.

| id | Class | T2 | T1 | STIR | Rationale |
|----|-------|----|----|------|-----------|
| 0 | background / air | 0-0.4 | 0-0.3 | 0-0.4 | noise floor after subtraction; all channels dark |
| 1 | csf | 3.5+ | 0-0.9 | 3.0+ | model 6.0 / 0.59 / 5.8; T1 dark separates from fat, STIR bright separates from fat |
| 2 | spinal cord / conus | 2.5-5.5 | 0.9-1.8 | 1.2-3.0 | model 4.2 / 1.3 / 1.9; below CSF on T2, brighter than muscle on T1 |
| 3 | cauda equina roots | 1.8-3.5 | 0.8-1.5 | 1.1-2.5 | model 2.7/1.1/1.6; only separable spatially in CSF; partial-volume average with CSF |
| 4 | disc nucleus (hydrated) | 3.0-7.0 | 0.8-1.5 | 2.0-4.5 | model 4.4/1.1/3.0; spatial inside_disc |
| 5 | annulus / desiccated disc | 0.6-2.6 | 0.6-1.3 | 0.5-1.8 | model 1.0-1.2 on all; same intensity as muscle, spatial required |
| 6 | vertebral marrow (fatty) | 1.8-4.5 | 1.3-2.6 | 0.3-1.4 | model 3.5/2.0/0.8; lower T1 bound 1.3 includes red-marrow mix |
| 7 | marrow edema-like | 3.0-6.5 | 0.5-1.5 | 1.8-5.0 | model 4.3/1.5/2.3 (T1 lowered by T1-dark behaviour); STIR bright |
| 8 | low-signal structures | 0-0.45 | 0-0.7 | 0-0.5 | cortical bone, ligament, tendon, flow void, air-in-body |
| 9 | fat | 3.0+ | 2.3+ | 0-1.0 | model 7.9/2.8/0.5; STIR null and T1 bright |
| 10 | skeletal muscle | 0.45-2.0 | 0.7-1.35 | 0.5-1.6 | reference tissue centered at 1.0 |
| 11 | joint/cyst fluid | 3.5+ | 0.4-1.1 | 3.0+ | CSF-like; spatial outside_canal; model 7.3/0.76/6.2 |
| 12 | viscera | 1.8-4.0 | 0.9-1.7 | 1.2-3.0 | kidney 3.6/1.2/2.4, bowel 2.9/1.3/1.9, liver lower (1.4/1.4/0.8 falls into muscle) |
| 13 | vessels | 3.0+ | 0.8-1.4 | 2.5+ | static blood 7.5/1.2/4.4; flowing blood goes to class 8 |

Priorities (higher wins): csf 90, joint/cyst fluid 80, nucleus 75, cord 70,
roots 60, marrow edema 62, fat 56, fatty marrow 57, vessels 45, viscera 30,
muscle 40, annulus 50, low-signal 20, background 0. Rationale: where CSF and
cyst fluid have identical intensities the spatial hint decides; nucleus
outranks cord (same T2 range) because it is spatially restricted to the disc
region; marrow outranks fat inside the vertebra (hint), fat wins outside it.

Defaults for opacity and visibility: CSF, nucleus, cord, roots, edema, fluid,
and vessels are visible by default with moderate opacity; muscle, viscera,
fat, and background are hidden or faint so the spine can be seen.

Palette (colorblind-aware, Okabe-Ito based with extra distinct hues) is set in
the JSON. Only color distinctness is important; the viewer lets the user
change every value.

## 9. Limitations and ambiguity

1. Dark-everything ambiguity: cortical bone, ligaments, tendon, flow void and air
   are all near zero on all three channels; they cannot be separated by
   intensity. Class 8 is the union. Distinguish with morphology:
   - cortical bone / endplate: thin shell at the boundary of the vertebral
     body mask (within 1-2 mm of the marrow boundary);
   - ligament: thin band along the posterior canal wall and anterior
     vertebral surface (ALL/PLL, ligamentum flavum posterior to the canal);
   - flow void: tubular structure running anterior to the vertebrae
     (aorta/IVC) or within the canal adjacent to CSF;
   - air: outside the body mask or inside bowel.
2. Roots vs CSF: roots are 1-3 voxels at 0.5 mm; partial volume with CSF makes
   their intensity trend toward CSF. A morphological approach is better:
   vessel-like structure detection (Frangi vesselness on T2) inside the
   canal mask below the conus, or an erosion/opening of the CSF mask.
3. Cord vs nucleus: same intensity range; separate with canal mask vs disc
   mask.
4. Annulus/desiccated disc vs muscle: identical medium intensity; require disc
   mask (region between adjacent endplates, bounded laterally by the
   vertebral body width).
5. Fat vs fatty marrow: separated only by location (inside the vertebral body
   component).
6. Red marrow and edema blend with muscle and disc on T1/T2 alone; STIR is
   decisive.
7. Partial volume: at 0.52 x 0.52 x 1.0 mm (0.5 mm slice spacing), the
   cortex (about 0.5-1 mm), endplate (about 1 mm), annulus lamellae, roots and
   ligament flavum (2-4 mm) are of the order of one to three voxels. Expect
   intermediate-intensity boundary voxels: for example the bone/fat interface
   gives a rim of intermediate T1 that satisfies muscle ranges. A
   post-processing step (3D majority filter or removal of components smaller
   than 5 voxels, plus a one-voxel closing for the cortical class) is
   recommended. The 2D sequences (T1, STIR) have typically 3-4 mm slices, so
   partial volume in the left-right direction is larger; classification should
   weight the T2 CUBE for geometry and use T1/STIR as contrast channels only
   after resampling.
8. Chemical shift: at 1.5 T the shift between fat and water is about 220 Hz,
   about 1-2 voxels depending on receive bandwidth, displacing fat-water
   boundaries (endplate dark/bright band).
9. Susceptibility and flow artifacts (CSF pulsation, hardware) produce
   spurious bright or dark voxels.
10. CUBE contrast depends on VFA and effective TE; T2-channel ranges should be
    calibrated against known tissues in the dataset before quantitative use.
11. The model values include assumptions [A]; population studies show
    large variation. Ranges are first guesses to be tuned in the viewer.
12. Age: in older adults, fat fraction is higher and marrow T1 shorter, so
    marrow lower-T1 limit may need to move up; disc T2 is lower on average.
13. Patient coil and B1 inhomogeneity at 1.5 T are moderate but non-zero;
    N4 must be applied before normalization.

## 10. References

1. de Bazelaire CMJ et al. MR imaging relaxation times of abdominal and
   pelvic tissues measured in vivo at 3.0 T: preliminary results. Radiology
   2004;230:652-659. https://pubs.rsna.org/doi/10.1148/radiol.2303021331
   (DASH copy: https://dash.harvard.edu/entities/publication/299d4e7e-6445-4fda-833e-693ca5728a0f)
2. Gold GE et al. Musculoskeletal MRI at 3.0 T: relaxation times and image
   contrast. AJR 2004;183:343-351. https://doi.org/10.2214/ajr.183.2.1830343
3. Bojorquez JZ et al. What are normal relaxation times of tissues at 3 T?
   Magn Reson Imaging 2017;35:69-80. https://doi.org/10.1016/j.mri.2016.08.021
4. Stanisz GJ et al. T1, T2 relaxation and magnetization transfer in tissue
   at 3 T. Magn Reson Med 2005;54:507-512. https://doi.org/10.1002/mrm.20605
   (cited for field-dependence background, [R])
5. Tissue relaxation table (liver 576-586/46 ms at 1.5 T, 818/42 ms at 3 T),
   Sensors 2014;14:2182. https://pmc.ncbi.nlm.nih.gov/articles/PMC3958261/table/t3-sensors-14-02182
6. Synthetic MRI of the spine, CSF 4273/1578 ms, cord 780/102 ms.
   https://pmc.ncbi.nlm.nih.gov/articles/PMC7410772 and https://www.ajnr.org/content/39/4/788
7. Typical 1.5 T tissue values (white matter 550/90, gray matter 940/100,
   CSF PD 1.0). AJNR 1997;18:447. https://www.ajnr.org/content/ajnr/18/3/447.full.pdf
8. Marinelli et al. Quantitative T2 mapping of lumbar discs, 1.5 T GE Signa,
   by Pfirrmann grade and age (108 to 53 ms; 132 to 86 ms). Result URL:
   https://pmc.ncbi.nlm.nih.gov/articles/PMC8128819 (author attribution and
   numbers taken from the search summary; full text not opened)
9. Trattnig group, T2 GRAPPATINI vs multi-echo SE in lumbar discs at 3 T
   (NP 101.3 / 116.1 ms; herniated about 51 ms; AF 47.7 ms). Eur Radiol 2020.
   https://link.springer.com/10.1007/s00330-020-07538-6
10. Radiopaedia, Modic classification. https://radiopaedia.org/articles/12146
11. Elster, MRIquestions: STIR (fat T1 about 260 ms, 0.69 x T1) and triple IR
    (fat null about 160 ms at 1.5 T). https://mriquestions.com/stir.html ,
    https://mriquestions.com/triple-ir.html
12. Variable flip angle 3D FSE: Busse RF et al. Optimized 3D FSE.
    https://pages.ucsd.edu/~msereno/569/readings/optim3DFSE.pdf ; spine VFA
    study https://www.ajnr.org/content/39/8/1568
13. Intensity normalization: Nyul and Udupa, standardizing the MR image
    intensity scale (patent US6584216, https://patents.google.com/patent/US6584216 );
    algorithm descriptions
    https://intensity-normalization.readthedocs.io/en/stable/algorithm.html ;
    impact on synthesis https://arxiv.org/pdf/1812.04652 ; Shah M et al.
    Evaluating intensity normalization on MRIs of human brain with multiple
    sclerosis. Med Image Anal 2011;15:267-282.
    https://doi.org/10.1016/j.media.2010.12.003 ([R])
14. Pfirrmann CWA et al. Magnetic resonance classification of lumbar
    intervertebral disc degeneration. Spine 2001;26:1873-1878.
    https://doi.org/10.1097/00007632-200109010-00011 ([R])
15. Vertebral marrow, fat fraction, age: 1.5 T fat fraction vs T1/T2*
    https://cds.ismrm.org/protected/17MProceedings/PDFfiles/5638.html ;
    1.5 T standardized T1 signal vs age https://pmc.ncbi.nlm.nih.gov/articles/PMC7055425 ;
    3 T water T2 vs age/PDFF
    https://portal.fis.tum.de/en/publications/physiological-variation-of-the-vertebral-bone-marrow-water-t2-rel/
    (attributions from search summaries; full text not opened)
16. Pfirrmann grade table with CSF-relative signal.
    https://pmc.ncbi.nlm.nih.gov/articles/PMC7296966/table/Tab1
17. Shinohara RT et al. Statistical normalization techniques for MRI
    (WhiteStripe). NeuroImage Clin 2014;6:9-19.
    https://doi.org/10.1016/j.nicl.2014.08.008 ([R])

## 11. Empirical calibration on the lumbar study (mri_lumbar)

Data: GE 1.5T lumbar spine; T2 = stack 4 (3D Sag T2 Cube v4, reference grid 512x512x210,
0.52 x 0.52 x 0.5 mm), T1 = stack 5 (Sag T1), STIR = stack 3 (Sag STIR TI 160 ms). The
pipeline (`dicomproc build`) denoises (GPU non-local means), bias-corrects (simplified N4) and
normalizes with the muscle-ratio method of section 7.3. Normalization log of this study:

- noise floor (median of lowest 20 percent outside the body): T2 0.0, T1 1.3, STIR 0.5 (raw units);
  the Cube background is zero filled, so the noise floor is essentially 0 on T2;
- T1 histogram modes: fat F = 891, muscle mode 303 (0.34 F, the model predicts 0.36);
- muscle mask 89 cm3 (posterior 40 percent of the body, eroded, largest component); raw medians
  above floor: T2 52.7, T1 296.4, STIR 81.6. Muscle on the Cube is therefore well above the noise
  floor and the T2 muscle reference is usable (no need for the alternative CSF reference);
- QC: fat/muscle on T1 = 3.01 (expected 2-3.5, pass); T2 P99 in the automatically found canal =
  13.8 x muscle (expected 4-30, pass).

Hand-identified regions on the mid-sagittal slice (sphere of 2.5-3 mm radius, `dicomproc roi`),
median [P10-P90] in muscle units, T2 / T1 / STIR:

| Region | T2 | T1 | STIR | Model (section 4.2) |
|--------|----|----|------|---------------------|
| CSF in the canal | 10.5 [4.6-12.5] | 0.56 [0.50-0.68] | 5.5 [4.6-6.4] | 6.0 / 0.59 / 5.8 |
| Vertebral body centre (fatty marrow) | 5.3 [5.0-5.7] | 2.47 [2.27-2.62] | 1.01 [0.99-1.06] | 3.5 / 2.0 / 0.8 |
| Disc centre | 1.45 [1.0-1.9] | 1.15 [1.1-1.2] | 0.87 [0.7-1.2] | NP degenerated 1.2 / 0.9 / 0.9 |
| Subcutaneous fat (posterior) | 7.4 [7.1-7.6] | 3.15 [3.0-3.2] | 0.97 [0.94-0.99] | 7.9 / 2.8 / 0.5 |
| Paraspinal muscle (reference) | 1.0 | 1.0 | 1.0 (0.91 mean) | 1.0 |

Class means after classification (`dicomproc stats`): CSF 8.8 / 0.65 / 4.7, nucleus 4.4 / 1.2 / 2.7,
annulus 1.5 / 1.05 / 0.83, fatty marrow 5.3 / 2.2 / 1.1, fat 6.7 / 2.8 / 1.0, muscle 1.1 / 1.0 / 0.9.

Observations and range changes (schema, ids, colours and priorities unchanged):

1. `marrow_fatty`: the default T2 range 1.8-4.5 excluded all measured marrow (T2 5.3; the model
   underestimates marrow T2 for a 114 ms CUBE with variable flip angle). With the default config the
   class had 0 voxels and marrow was labelled fat or left unclassified. New ranges:
   T2 1.8-4.5 -> 3.0-6.5, T1 1.3-2.6 -> 1.3-2.9, STIR 0.3-1.4 -> 0.3-1.6 (the measured T1 2.47 and
   STIR 1.0-1.1 are also close to the old upper/lower limits). After the change 147 cm3 of marrow
   are labelled, filling the vertebral bodies (see qc images).
2. `fat`: STIR upper limit 1.0 -> 1.5. Measured fat STIR is 0.97 (the model's 0.5 assumes a perfect
   null; TI 160 ms is slightly off the fat null), so the old limit sat on the median and cut half of
   the fat. T2 >= 3.0 and T1 >= 2.3 are kept (measured 7.4 and 3.15).
3. `muscle`: T2 lower limit 0.45 -> 0.2 and T1 lower limit 0.7 -> 0.6. Measured muscle P10 is 0.32
   (T2) and 0.64 (T1): fatty streaks and partial volume make the muscle distribution wider than the
   +-30 percent assumed; with the old limits ~30 percent of muscle fell into low_signal or stayed
   unclassified.
4. Unchanged and consistent with the measurements: CSF (>= 3.5 / <= 0.9 / >= 3.0; measured
   10.5 / 0.56 / 5.5), annulus/desiccated disc (0.6-2.6 / 0.6-1.3 / 0.5-1.8; measured 1.45 /
   1.15 / 0.87), low_signal, background. The nucleus, edema, vessels and fluid classes only find a
   few cm3 in this study (no voxels match the hydrated-nucleus range).

Other findings that affect interpretation:

- T1 and STIR are thick-slice stacks acquired with an oblique slab; after resampling they cover only
  ~72 percent of the Cube volume (27.8 percent of voxels are NaN). Fat and fluid are not separable
  on T2 alone (both bright), so `SegmentOptions::minPresentChannels` (default 2) requires at least
  two channels with data for a class to match; T2-only regions stay unlabelled instead of showing
  spurious "fluid".
- The dominant uncertainty is anatomical, not intensity: the spatial hints (canal, vertebral body,
  disc masks, see `src/core/spatial.cpp`) decide marrow vs fat and annulus vs muscle. They were
  validated visually on this study only.

### 11.1 Later changes (disc annulus, cleaner labels)

5. `disc_annulus`: T2 0.6-2.6 -> 0.4-3.0 and STIR 0.5-1.8 -> 0.2-1.8. Evidence: after the disc mask
   was fixed, the six reference disc centres (sphere r = 2 mm, `dicomproc roi`) measured T2 1.3-2.2
   (median 1.75), T1 1.07-1.19 and STIR 0.37-0.87 (e.g. L4-L5 at x = -7: 1.82 / 1.07 / 0.84,
   P10 of STIR 0.37; T12-L1: 2.21 / 1.15 / 1.09, P10 of STIR 0.41). With the old STIR lower bound
   of 0.5 between 15 and 40 percent of the voxels inside the disc mask were left unclassified;
   after the change 82 cm3 of annulus are labelled and the six discs are continuous in the
   sagittal QC images.
6. `low_signal` now carries the spatial hint `spine_region` (vertebral bodies + discs + canal
   dilated by 8 mm, plus a prism behind the canal for the posterior elements). Outside the spine
   this class is mostly air, flow void and noise. Every class except background is additionally
   restricted to the hole-filled body mask. Class volumes (cm3) before -> after: low_signal
   585 -> 4.7, muscle 589 -> 531, viscera 31 -> 7.5, fluid 1.65 -> 0.22, fat 856 -> 831; the
   other classes changed by less than 5 percent (speckle removal only).
7. Classes csf, spinal_cord, cauda_equina, disc_nucleus, disc_annulus and marrow_fatty carry
   `"allow_single_channel": true`: with their restrictive spatial hint (canal, disc, vertebral
   body) they may be classified from T2 alone, so these structures continue past the edge of the
   T1/STIR slab without a planar cut. marrow_edema (needs STIR) and the unconstrained classes
   (fat, muscle, viscera, fluid, vessels) still need two channels.

### 11.2 Class 14: posterior_elements

- Rationale: the posterior arch (pedicles, laminae, facet joints, spinous process) carries
  diagnostic findings (for example facet joint changes) and must be visible in 3-D.
  Its cancellous marrow behaves like vertebral marrow but is less fatty; cortex is dark and ends
  up in low_signal. Muscle (T1 about 1.0) and subcutaneous / epidural fat (T2 7.4, T1 3.15) lie
  next to it, so the box is narrower than fatty marrow on the fat side.
- Ranges (muscle = 1): T2 3.0-6.5, T1 1.7-2.9, STIR 0.3-1.6; priority 58 (above fat 56 and
  marrow 57, so arch marrow is not called fat); may be classified from T2 alone inside the arch
  mask (`allow_single_channel`). First attempt T1 1.4-2.9 and T2 2.0-6.5 labelled 222 cm3, mostly
  fatty-infiltrated muscle and partial-volume voxels behind the spine; tightening to the values
  above gave 94 cm3 hugging the canal.
- Spatial hint `posterior_arch`: prism around the canal (centre line and width from the canal
  mask): from 4 mm in front of the canal's anterior wall to 18 mm behind its posterior wall
  laterally (+-30 mm), and to 36 mm behind it within +-9 mm of the midline (spinous process);
  canal, vertebral bodies and discs are excluded. Colour [160,210,60].
- Disc mask constraints added at the same time: a disc is only labelled between two vertebral
  footprints whose midline area is at least 0.45 x the median footprint area, its lateral extent
  is the intersection of the x-extents of the bodies above and below, and its AP extent is the
  union of the footprint columns present both above and below the gap. This removed the rounded
  mass below L5-S1 that came from the sacral ala.
