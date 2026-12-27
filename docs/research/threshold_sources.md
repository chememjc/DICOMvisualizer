# Default threshold sources for the MRI+CT tissue viewer

Generated 2026-12-10. Citation metadata (authors, year, title, journal, volume:pages, DOI, PMID) was verified against PubMed. Support types: **direct** = the paper states the number; **derived** = computed or inferred from the paper data (method given); **convention** = standard textbook/society practice or value not found in a retrievable source; **local calibration** = viewer-specific choice with no published value.

Verification caveats: PubMed abstracts only (full texts of Mitsiopoulos, Gold, Agatston, Bae, Webb not retrievable); Radiopaedia read only via search summary; Gold 2004 and de Bazelaire 2004 1.5 T tables were not retrievable, so 1.5 T relaxation times below are derived from 3 T values and the stated mean field-strength change, not measured values.

## Corrections to the request

- Hangartner 2007 is J Musculoskelet Neuronal Interact 7(1):9-16 (not J Clin Densitom 10:330).
- Boyce 2010 is AJR 194(3):623-628 (not Abdom Imaging).
- Link 2000 (Radiology 217:855) is a calcaneal MR study, unrelated to the extended CT scale; not used.
- Mitsiopoulos 1998, Kvist 1988 and Agatston 1990 abstracts do not state HU ranges/thresholds; the numbers are cited from Aubrey 2014 (fat/muscle) or as method convention (130 HU).
- New and Aronow 1976 abstract has no numeric Hct relation; Pickhardt 160/110 HU thresholds and Gevenois -950 HU are confirmed verbatim.

## A. CT Hounsfield unit defaults

HU definition: water = 0, air = -1000 (Hounsfield 1973; convention). 12-bit scales clip at 3071; scanner-to-scanner and kVp variation of several HU is documented (Lamba 2014).

| Class | Modality | Default range (HU) | Support | Refs | Notes |
|---|---|---|---|---|---|
| air_outside_body | CT | -1024 .. -500 | convention | HOUNSFIELD1973 | Air = -1000 HU by definition; the air/skin boundary (partial volume) lies around -400..-500 HU, so a body mask threshold of about -500 HU is a local calibration choice, not a published value. |
| lung_parenchyma_normal | CT | -900 .. -700 | convention | GEVENOIS1995, GEVENOIS1996 | Normal aerated lung roughly -900..-700 HU depends on inspiration level. Lower bound for emphysema -950 is direct. |
| emphysema_low_attenuation_lung | CT | -1024 .. -950 | direct | GEVENOIS1995, GEVENOIS1996 | -950 HU is the threshold best matching macroscopic/microscopic emphysema (thresholds -900..-970 tested). -910 HU is common but not stated in the abstracts (convention). |
| fat_adipose_tissue | CT | -190 .. -30 | direct | AUBREY2014, MITSIOPOULOS1998, KVIST1988, LAMBA2014 | Aubrey 2014 states -190..-30 HU. Alternative narrower -150..-50 HU is convention (reduces partial volume). Measured subcutaneous fat means -103..-113 HU (Lamba). |
| skeletal_muscle | CT | -29 .. 150 | direct | AUBREY2014, MITSIOPOULOS1998, LAMBA2014 | -29..+150 is the segmentation range; healthy muscle mean about 44..49 HU (psoas, Lamba). Low-attenuation muscle / myosteatosis sub-range -29..+29 HU is convention (not verified in a retrieved abstract). |
| water_fluid_csf | CT | 0 .. 20 | convention | HOUNSFIELD1973 | Water = 0 HU by definition; CSF/simple fluid typically 0..15-20 HU. Numeric CSF range is textbook convention. |
| soft_tissue_generic | CT | 20 .. 80 | derived | LAMBA2014, BOYCE2010 | Union of measured unenhanced organ means: kidney 24.5-29.5, spleen 37.7-44.3, liver 47.5-58.8, muscle 44-49 HU, with SD margin. |
| blood_unenhanced | CT | 30 .. 55 | derived | NEW1976, DELAVEGAMUNS2019 | Classic 30..45 HU but measured control venous sinus blood 47-49 HU (children); depends on hematocrit (New & Aronow). Default widened to 30..55. |
| liver_unenhanced | CT | 45 .. 70 | direct | BOYCE2010, KODAMA2007, LAMBA2014 | Mean 58.8 +/- 10.8 HU (Boyce, n=3357); 47.5-50.4 (Lamba). <= 40 HU suggests steatosis; liver/spleen ratio <= 1.1 also used; Kodama favours liver-only measurement. Scanner dependent. |
| spleen_unenhanced | CT | 35 .. 55 | derived | LAMBA2014, BOYCE2010 | Lamba 37.7-44.3 HU; with liver/spleen ratio > 1.1 normal (Boyce) spleen is usually a bit lower than liver. |
| kidney_unenhanced | CT | 20 .. 40 | direct | LAMBA2014 | Renal cortex 24.5-29.5 HU in Lamba; range widened for medulla/scanner variation. |
| brain_gray_matter | CT | 32 .. 45 | convention | KAMALIAN2016, WANG2018GWR | Textbook 35-45 HU. Gray/white ratio on CT is only about 1.1-1.2, so GM and WM overlap in noise; treat GM/WM split as low confidence. |
| brain_white_matter | CT | 20 .. 35 | convention | KAMALIAN2016, WANG2018GWR | Textbook 20-30 HU; upper bound widened to respect GM/WM ratio ~1.1-1.2 and noise. |
| acute_hemorrhage_clot | CT | 50 .. 90 | derived | DELAVEGAMUNS2019, KAMALIAN2016 | Acute thrombosed sinus 66.2 +/- 5.3 HU (direct, pediatric); acute hematoma 50..90 HU is neuroradiology convention (not quoted in retrieved abstracts). |
| iv_contrast_enhanced_vessel | CT | 150 .. 500 | convention | BAE2010 | Arterial-phase CTA lumen commonly 150..500+ HU; depends on iodine dose, rate, kVp and timing. Open-ended above 500. |
| calcification | CT | 130 .. 3071 | convention | AGATSTON1990 | 130 HU is the Agatston lesion threshold (method convention, not stated in the abstract). |
| cancellous_trabecular_bone | CT | 100 .. 300 | derived | PICKHARDT2013, SCHREIBER2011 | L1 trabecular: <= 110 HU strongly specific for osteoporosis, <= 160 HU sensitive, NPV 99 pct above 200 HU (Pickhardt). Healthy young adults higher (up to ~300). Contrast does not materially change values. |
| cortical_bone | CT | 700 .. 2000 | derived | CASEY2015, SCHNEIDER1996, SCHNEIDER2000, PREVRHAL1999 | Only quantitative bone range retrieved: 550-2000 HU for bone/dentine/cement (equine). Measured cortical HU falls in thin cortex (< 2-3x FWHM; Prevrhal) due to partial volume. Open-ended above 2000. |
| dental_enamel | CT | 2500 .. 3071 | derived | CASEY2015 | Enamel > 2500 HU (equine teeth); human enamel value is convention/local calibration. Clips at 3071 on 12-bit scale. |
| metal_implant | CT | 3000 .. 3071 | convention | COOLENS2003, KATSURA2018 | 12-bit CT scale saturates at 3071 HU; extended CT scale needed to separate metals (Coolens). Metal causes streaks, beam hardening, photon starvation (Katsura). Threshold > ~2500-3000 HU is local calibration. |

### Edge / partial-volume criteria for bone

| Item | Value | Support | Refs | Notes |
|---|---|---|---|---|
| Bone surface (edge) threshold | 50 pct (half maximum; 49 pct measured) of the density step between bone and neighbour | direct | HANGARTNER2007, PREVRHAL1999 | Geometry threshold differs from density threshold (95 pct of max). |
| Cortical thickness reliability | error < 10 pct only above ~0.9 mm (0.7 mm high-res kernel); density only above 2-3x FWHM (2-2.5 mm) | direct | PREVRHAL1999 | Below this, measured cortical HU falls with thickness. |
| Sub-millimetre cortex | simple and 50 pct relative thresholds fail or are biased (0.25 +/- 0.69 mm and 0.90 +/- 0.92 mm); model fitting reaches 0.3 mm | direct | TREECE2010 | |
| Thin bone partial volume | 1.0 mm collimation gave false dehiscence in 18/100 control ears, 0.5 mm none | direct | BELDEN2003 | Use thin slices and avoid hard HU cut-offs on thin bone. |
| Vertebral shell thickness | ~0.35 mm (< 0.5 mm) | direct | SILVA1994 | Clinical CT overestimates >= 2x. |

### Metal artifact

Metal produces streaks from photon starvation and beam hardening; MAR and high-keV virtual monochromatic images reduce them (KATSURA2018). Extended CT scale and per-material windowing are needed to separate implants (COOLENS2003).

## B. CT window presets (center / width, HU)

| Preset | Modality | Center / width | Support | Refs | Notes |
|---|---|---|---|---|---|
| brain | CT | 40 / 80 | convention | RADIOPAEDIA_WINDOWING, LEV1999 | Lev 1999 locally used standard center 20 / width 80; 40/80 is the widely listed preset. |
| subdural | CT | 50 / 130 | convention | RADIOPAEDIA_WINDOWING | Radiopaedia subdural window W130/L50; alternative L70-100, W150-300. |
| subdural_alt | CT | 75 / 215 | convention | RADIOPAEDIA_WINDOWING |  |
| stroke | CT | 32 / 8 | direct | LEV1999 | Lev 1999: initial level 32 HU, width 8 HU, user-adjusted. |
| temporal_bone | CT | 600 / 2800 | convention | RADIOPAEDIA_WINDOWING |  |
| temporal_bone_alt | CT | 700 / 4000 | convention | RADIOPAEDIA_WINDOWING |  |
| soft_tissue | CT | 40 / 400 | convention | WEBB2020 |  |
| soft_tissue_alt | CT | 50 / 350 | convention | WEBB2020, RADIOPAEDIA_WINDOWING |  |
| liver | CT | 60 / 150 | convention | RADIOPAEDIA_WINDOWING | Radiopaedia lists level 30 / width 150; level 60 is common practice (range 30-60) -- local choice. |
| mediastinum | CT | 50 / 350 | convention | RADIOPAEDIA_WINDOWING, WEBB2020 |  |
| lung | CT | -600 / 1500 | convention | RADIOPAEDIA_WINDOWING, WEBB2020 |  |
| lung_alt | CT | -700 / 1500 | convention | WEBB2020 |  |
| bone | CT | 400 / 1800 | convention | RADIOPAEDIA_WINDOWING |  |
| bone_alt | CT | 500 / 2000 | convention | WEBB2020 |  |
| bone_alt2 | CT | 300 / 1500 | convention | WEBB2020 |  |
| metal | CT | 1000 / 4000 | local calibration | COOLENS2003 | No published preset retrieved; Coolens 2003 says display window must be chosen per implant material on the extended CT scale. Default is a local calibration. |

## C. MRI signal relationships

### C1. Relaxation times (ms)

| Tissue | Field (T) | T1 | T2 | Support | Refs |
|---|---|---|---|---|---|
| fat (subcutaneous) | 3.0 | 393 | 58 | direct (3 T, mean of two studies); 1.5 T derived | DEBAZELAIRE2004, JORDAN2013 |
| fat (subcutaneous) | 1.5 | 325 | 63.0 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | DEBAZELAIRE2004, JORDAN2013, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| fatty (yellow) marrow | 3.0 | 381 | 52 | direct (3 T femoral marrow); 1.5 T derived | JORDAN2013 |
| fatty (yellow) marrow | 1.5 | 315 | 56.5 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | JORDAN2013, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| red marrow (vertebral, mixed) | 3.0 | 586 | 49 | direct (3 T L4 marrow); 1.5 T derived | DEBAZELAIRE2004, KUGEL2001 |
| red marrow (vertebral, mixed) | 1.5 | 484 | 53.3 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | DEBAZELAIRE2004, KUGEL2001, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| skeletal muscle | 3.0 | 1077 | 29 | direct (3 T; T1 mean of 898 and 1256); 1.5 T derived | DEBAZELAIRE2004, JORDAN2013 |
| skeletal muscle | 1.5 | 890 | 31.5 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | DEBAZELAIRE2004, JORDAN2013, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| tendon/ligament | 3.0 | 1000 | 5 | convention: short T2 (a few ms), value is an estimate | ROBSON2003 |
| tendon/ligament | 1.5 | 826 | 5.4 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | ROBSON2003, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| fluid / joint fluid | 3.0 | 2565 | 653 | direct (3 T synovial fluid); 1.5 T derived | JORDAN2013 |
| fluid / joint fluid | 1.5 | 2120 | 709.8 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | JORDAN2013, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| CSF | 3.0 | 4000 | 2000 | convention (free water, T1 ~4 s, T2 ~2 s) | BOJORQUEZ2017 |
| CSF | 1.5 | 3306 | 2173.9 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | BOJORQUEZ2017, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| hyaline cartilage | 3.0 | 1016 | 39 | direct (3 T); 1.5 T derived | JORDAN2013 |
| hyaline cartilage | 1.5 | 840 | 42.4 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | JORDAN2013, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| intervertebral disc | 3.0 | 1100 | 90 | convention estimate (not verified) | BOJORQUEZ2017 |
| intervertebral disc | 1.5 | 909 | 97.8 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | BOJORQUEZ2017, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| brain gray matter | 3.0 | 1331 | 95 | T1 direct (3 T); T2 convention | WANSAPURA1999, BOJORQUEZ2017 |
| brain gray matter | 1.5 | 1100 | 103.3 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | WANSAPURA1999, BOJORQUEZ2017, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| brain white matter | 3.0 | 832 | 70 | T1 direct (3 T); T2 convention | WANSAPURA1999, BOJORQUEZ2017 |
| brain white matter | 1.5 | 688 | 76.1 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | WANSAPURA1999, BOJORQUEZ2017, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| liver | 3.0 | 809 | 34 | direct (3 T); 1.5 T derived | DEBAZELAIRE2004 |
| liver | 1.5 | 669 | 37.0 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | DEBAZELAIRE2004, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| spleen | 3.0 | 1328 | 61 | direct (3 T); 1.5 T derived | DEBAZELAIRE2004 |
| spleen | 1.5 | 1098 | 66.3 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | DEBAZELAIRE2004, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| kidney | 3.0 | 1340 | 78 | direct (3 T, cortex/medulla mean); 1.5 T derived | DEBAZELAIRE2004 |
| kidney | 1.5 | 1107 | 84.8 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | DEBAZELAIRE2004, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |
| cortical bone | 3.0 | 223 | 0.39 | direct (T1 ~223 ms, T2* ~0.39-0.5 ms) | REICHERT2005, DU2010 |
| cortical bone | 1.5 | 184 | 0.39 | derived: 3 T value scaled by de Bazelaire 2004 mean change (T1 x 1/1.21, T2 x 1/0.92); not a measured 1.5 T value | REICHERT2005, DU2010, DEBAZELAIRE2004, GOLD2004, BOTTOMLEY1984 |

Cortical bone T2* is under 1 ms (0.39-0.50 ms), so it is a signal void on routine sequences and needs UTE (REICHERT2005, DU2010, ROBSON2003). 3 T relaxation spread across the literature is large (BOJORQUEZ2017); T1 rises with field while T2 is nearly constant or slightly shorter (STANISZ2005, GOLD2004, BOTTOMLEY1984).

### C2. Signal ratio to skeletal muscle (= 1.0)

Model: Spin-echo model S = PD*(1-exp(-TR/T1))*exp(-TE/T2), ratio to skeletal muscle at the same field. T1w SE TR/TE 500/15 ms; T2w FSE TR/TE 4000/100 ms; PD TR/TE 2500/15 ms; STIR S = PD*|1-2exp(-TI/T1)+exp(-TR/T1)|*exp(-TE/T2), TR/TE 4000/60, TI = 0.693*T1(fat) (fat null; fat-suppressed fluid-sensitive proxy). Range = min/max over 1.5 T and 3 T, widened by x0.8 / x1.25 for relaxation-time spread (Bojorquez 2017). PD values are relative water/fat proton density estimates (convention).

| Tissue | T1w SE | T2w FSE | STIR / fat-sat fluid | PD | Support | Refs |
|---|---|---|---|---|---|---|
| fat (subcutaneous) | 2.11-3.57 | 4.51-8.18 | 0.00-0.00 | 1.23-2.04 | derived (signal equation) from: direct (3 T, mean of two studies); 1.5 T derived | DEBAZELAIRE2004, JORDAN2013, BOTTOMLEY1984 |
| fatty (yellow) marrow | 1.85-3.13 | 3.34-5.96 | 0.08-0.13 | 1.06-1.76 | derived (signal equation) from: direct (3 T femoral marrow); 1.5 T derived | JORDAN2013, BOTTOMLEY1984 |
| red marrow (vertebral, mixed) | 1.20-1.96 | 2.44-4.30 | 0.68-1.16 | 0.85-1.39 | derived (signal equation) from: direct (3 T L4 marrow); 1.5 T derived | DEBAZELAIRE2004, KUGEL2001, BOTTOMLEY1984 |
| skeletal muscle | 1.00-1.00 | 1.00-1.00 | 1.00-1.00 | 1.00-1.00 | derived (signal equation) from: direct (3 T; T1 mean of 898 and 1256); 1.5 T derived | DEBAZELAIRE2004, JORDAN2013, BOTTOMLEY1984 |
| tendon/ligament | 0.00-0.10 | 0.00-0.05 | 0.00-0.05 | 0.00-0.10 | derived (signal equation) from: convention: short T2 (a few ms), value is an estimate | ROBSON2003, BOTTOMLEY1984 |
| fluid / joint fluid | 0.78-1.24 | 18.05-34.56 | 7.47-12.71 | 1.15-1.84 | derived (signal equation) from: direct (3 T synovial fluid); 1.5 T derived | JORDAN2013, BOTTOMLEY1984 |
| CSF | 0.53-0.83 | 16.42-30.67 | 6.96-11.51 | 0.87-1.43 | derived (signal equation) from: convention (free water, T1 ~4 s, T2 ~2 s) | BOJORQUEZ2017, BOTTOMLEY1984 |
| hyaline cartilage | 0.90-1.42 | 1.72-2.89 | 1.19-1.95 | 0.87-1.37 | derived (signal equation) from: direct (3 T); 1.5 T derived | JORDAN2013, BOTTOMLEY1984 |
| intervertebral disc | 1.13-1.81 | 7.14-13.40 | 3.06-5.34 | 1.14-1.83 | derived (signal equation) from: convention estimate (not verified) | BOJORQUEZ2017, BOTTOMLEY1984 |
| brain gray matter | 0.96-1.53 | 7.25-13.53 | 3.39-5.85 | 1.08-1.70 | derived (signal equation) from: T1 direct (3 T); T2 convention | WANSAPURA1999, BOJORQUEZ2017, BOTTOMLEY1984 |
| brain white matter | 1.13-1.82 | 4.59-8.49 | 1.75-3.05 | 0.97-1.58 | derived (signal equation) from: T1 direct (3 T); T2 convention | WANSAPURA1999, BOJORQUEZ2017, BOTTOMLEY1984 |
| liver | 1.01-1.61 | 1.24-2.03 | 0.80-1.30 | 0.86-1.37 | derived (signal equation) from: direct (3 T); 1.5 T derived | DEBAZELAIRE2004, BOTTOMLEY1984 |
| spleen | 0.89-1.40 | 4.22-7.53 | 2.45-4.11 | 0.99-1.56 | derived (signal equation) from: direct (3 T); 1.5 T derived | DEBAZELAIRE2004, BOTTOMLEY1984 |
| kidney | 0.92-1.47 | 5.86-10.75 | 3.00-5.11 | 1.04-1.64 | derived (signal equation) from: direct (3 T, cortex/medulla mean); 1.5 T derived | DEBAZELAIRE2004, BOTTOMLEY1984 |
| cortical bone | 0.00-0.05 | 0.00-0.05 | 0.00-0.05 | 0.00-0.05 | derived (signal equation) from: direct (T1 ~223 ms, T2* ~0.39-0.5 ms) | REICHERT2005, DU2010, BOTTOMLEY1984 |

Proton density (relative to water = 1) values used (0.20 cortical bone to 1.00 fluid) are convention estimates (bone water ~22 pct, DU2010); they scale T1w/PD ratios linearly. Fat appears bright on T1w, intermediate-bright on FSE T2w and nulled on STIR/fat-sat by construction. Ratios are a starting point for generic presets, not measured intensities.

### C3. Marrow fat fraction and cortical rim

| Item | Value | Refs |
|---|---|---|
| marrow_fat_fraction | vertebral proton fat fraction 24 pct (11-20 y) to 54 pct (>= 61 y), 1.5 T; men 50-58 pct at mean 73 y; postmenopausal women L1-L3 67-69 pct | KUGEL2001, GRIFFITH2005, BAUM2012 |
| cortical_rim_thickness | vertebral shell and endplate ~0.35 mm (< 0.5 mm); long-bone diaphysis 2-6 mm is convention (no verified citation retrieved); CT overestimates thin shells >= 2x | SILVA1994, PREVRHAL1999, TREECE2010 |
| wm_referenced_normalization | normalise MR intensity to normal-appearing white matter (WhiteStripe) | SHINOHARA2014 |

Vertebral cortical shell ~0.3-0.5 mm (SILVA1994). The 2-6 mm long-bone diaphyseal cortex figure is convention; no verified citation was found. White-matter-referenced normalization: SHINOHARA2014.

## Reference list

**HOUNSFIELD1973** -- Hounsfield GN (1973). Computerized transverse axial scanning (tomography). 1. Description of system. *Br J Radiol* 46(552):1016-1022. DOI: 10.1259/0007-1285-46-552-1016. PMID: 4757352. URL: https://pubmed.ncbi.nlm.nih.gov/4757352/
  Supports: Original description of CT numbers; water and air as reference points of the scale (water = 0, air = -1000 on the HU scale as later standardised). The abstract is not available in PubMed; the scale definition is textbook convention.

**KVIST1988** -- Kvist H, Chowdhury B, Grangard U, Tylen U, Sjostrom L (1988). Total and visceral adipose-tissue volumes derived from measurements with computed tomography in adult men and women: predictive equations. *Am J Clin Nutr* 48(6):1351-1361. DOI: 10.1093/ajcn/48.6.1351. PMID: 3202084. URL: https://pubmed.ncbi.nlm.nih.gov/3202084/
  Supports: CT adipose tissue volume methodology (origin of the CT body-composition approach). The -190..-30 HU range is NOT stated in the PubMed abstract; the range is cited from AUBREY2014.

**MITSIOPOULOS1998** -- Mitsiopoulos N, Baumgartner RN, Heymsfield SB, Lyons W, Gallagher D, Ross R (1998). Cadaver validation of skeletal muscle measurement by magnetic resonance imaging and computerized tomography. *J Appl Physiol (1985)* 85(1):115-122. DOI: 10.1152/jappl.1998.85.1.115. PMID: 9655763. URL: https://pubmed.ncbi.nlm.nih.gov/9655763/
  Supports: Cadaver validation that CT-segmented adipose-tissue-free skeletal muscle area (r = 0.99, SEE 3.8 cm2) and interstitial/subcutaneous adipose tissue agree with cadaver values. The HU thresholds are not in the abstract (full text not retrievable); numeric ranges are taken from AUBREY2014.

**AUBREY2014** -- Aubrey J, Esfandiari N, Baracos VE, Buteau FA, Frenette J, Putman CT, Mazurak VC (2014). Measurement of skeletal muscle radiation attenuation and basis of its biological variation. *Acta Physiol (Oxf)* 210(3):489-497. DOI: 10.1111/apha.12224. PMID: 24393306. URL: https://pubmed.ncbi.nlm.nih.gov/24393306/
  Supports: Abstract: "intermuscular adipose tissue [from -190 to -30 HU] and muscle (-29 HU to +150 HU)"; notes inconsistent cut-offs between studies; reduced mean muscle attenuation reflects fat infiltration.

**GEVENOIS1995** -- Gevenois PA, de Maertelaer V, De Vuyst P, Zanen J, Yernault JC (1995). Comparison of computed density and macroscopic morphometry in pulmonary emphysema. *Am J Respir Crit Care Med* 152(2):653-657. DOI: 10.1164/ajrccm.152.2.7633722. PMID: 7633722. URL: https://pubmed.ncbi.nlm.nih.gov/7633722/
  Supports: Abstract: of eight thresholds -900..-970 HU, the only level with no significant difference between HRCT and macroscopic morphometry was -950 HU.

**GEVENOIS1996** -- Gevenois PA, De Vuyst P, de Maertelaer V, Zanen J, Jacobovitz D, Cosio MG, Yernault JC (1996). Comparison of computed density and microscopic morphometry in pulmonary emphysema. *Am J Respir Crit Care Med* 154(1):187-192. DOI: 10.1164/ajrccm.154.1.8680679. PMID: 8680679. URL: https://pubmed.ncbi.nlm.nih.gov/8680679/
  Supports: Abstract: thresholds -900..-970 HU tested; strongest correlation with microscopic emphysema at -950 HU; area below -950 HU is a valid emphysema index. The -910 HU value is NOT stated in the abstract (convention only).

**AGATSTON1990** -- Agatston AS, Janowitz WR, Hildner FJ, Zusmer NR, Viamonte M, Detrano R (1990). Quantification of coronary artery calcium using ultrafast computed tomography. *J Am Coll Cardiol* 15(4):827-832. DOI: 10.1016/0735-1097(90)90282-t. PMID: 2407762. URL: https://pubmed.ncbi.nlm.nih.gov/2407762/
  Supports: Origin of the calcium score based on area and peak HU of calcific lesions. The 130 HU lesion threshold is the standard Agatston method convention; it is not spelled out in the abstract.

**PICKHARDT2013** -- Pickhardt PJ, Pooler BD, Lauder T, del Rio AM, Bruce RJ, Binkley N (2013). Opportunistic screening for osteoporosis using abdominal computed tomography scans obtained for other indications. *Ann Intern Med* 158(8):588-595. DOI: 10.7326/0003-4819-158-8-201304160-00003. PMID: 23588747. URL: https://pubmed.ncbi.nlm.nih.gov/23588747/
  Supports: Abstract: L1 trabecular attenuation <= 160 HU 90% sensitive and 110 HU > 90% specific for osteoporosis; PPV >= 68% below 100 HU; NPV 99% above 200 HU; IV contrast did not affect performance.

**SCHREIBER2011** -- Schreiber JJ, Anderson PA, Rosas HG, Buchholz AL, Au AG (2011). Hounsfield units for assessing bone mineral density and strength: a tool for osteoporosis management. *J Bone Joint Surg Am* 93(11):1057-1063. DOI: 10.2106/JBJS.J.00160. PMID: 21655899. URL: https://pubmed.ncbi.nlm.nih.gov/21655899/
  Supports: Abstract: lumbar vertebral HU correlate significantly with DXA BMD, T-score, age and compressive strength (p < 0.001). Numeric HU values are not in the abstract.

**BAE2010** -- Bae KT (2010). Intravenous contrast medium administration and scan timing at CT: considerations and approaches. *Radiology* 256(1):32-61. DOI: 10.1148/radiol.10090908. PMID: 20574084. URL: https://pubmed.ncbi.nlm.nih.gov/20574084/
  Supports: Review of IV contrast enhancement kinetics and scan timing for CTA/parenchymal phases. The 150-500+ HU arterial range is an interpretive convention based on this literature, not a single quoted number.

**KODAMA2007** -- Kodama Y, Ng CS, Wu TT, Ayers GD, Curley SA, Abdalla EK, Vauthey JN, Charnsangavej C (2007). Comparison of CT methods for determining the fat content of the liver. *AJR Am J Roentgenol* 188(5):1307-1312. DOI: 10.2214/AJR.06.0992. PMID: 17449775. URL: https://pubmed.ncbi.nlm.nih.gov/17449775/
  Supports: Abstract: unenhanced liver-only attenuation best predicts pathologic fat content (R2 0.646-0.649) versus liver-spleen difference/ratio (R2 0.523, 0.565); unenhanced CT much better than portal-phase CT.

**BOYCE2010** -- Boyce CJ, Pickhardt PJ, Kim DH, Taylor AJ, Winter TC, Bruce RJ, Lindstrom MJ, Hinshaw JL (2010). Hepatic steatosis (fatty liver disease) in asymptomatic adults identified by unenhanced low-dose CT. *AJR Am J Roentgenol* 194(3):623-628. DOI: 10.2214/AJR.09.2590. PMID: 20173137. URL: https://pubmed.ncbi.nlm.nih.gov/20173137/
  Supports: Abstract: mean unenhanced liver attenuation 58.8 +/- 10.8 HU in 3357 adults; liver <= 40 HU = moderate-severe steatosis; liver/spleen ratio <= 1.1 flags milder steatosis. (Note: Boyce 2010 is AJR 194:623, not Abdom Imaging.)

**NEW1976** -- New PF, Aronow S (1976). Attenuation measurements of whole blood and blood fractions in computed tomography. *Radiology* 121(3 Pt 1):635-640. DOI: 10.1148/121.3.635. PMID: 981659. URL: https://pubmed.ncbi.nlm.nih.gov/981659/
  Supports: Studies attenuation of whole blood and fractions (MeSH: hematocrit, hemoglobin); numeric Hct dependence not in the abstract. Used only to support that unclotted blood attenuation depends on hematocrit/hemoglobin.

**DELAVEGAMUNS2019** -- de la Vega Muns G, Quencer R, Ezuddin NS, Saigal G (2019). Utility of Hounsfield unit and hematocrit values in the diagnosis of acute venous sinus thrombosis in unenhanced brain CTs in the pediatric population. *Pediatr Radiol* 49(2):234-239. DOI: 10.1007/s00247-018-4273-y. PMID: 30327829. URL: https://pubmed.ncbi.nlm.nih.gov/30327829/
  Supports: Abstract (children, n=46): control venous sinus blood 48.9 +/- 3.13 HU; non-thrombosed 47.2 +/- 4.5 HU; acute thrombosed sinus 66.2 +/- 5.3 HU; cut-off 58 HU. Direct for sinus blood and acute clot.

**LAMBA2014** -- Lamba R, McGahan JP, Corwin MT, Li CS, Tran T, Seibert JA, Boone JM (2014). CT Hounsfield numbers of soft tissues on unenhanced abdominal CT scans: variability between two different manufacturers' MDCT scanners. *AJR Am J Roentgenol* 203(5):1013-1020. DOI: 10.2214/AJR.12.10037. PMID: 25341139. URL: https://pubmed.ncbi.nlm.nih.gov/25341139/
  Supports: Table 2 (read from PMC5015439): liver 47.5-50.4 HU, spleen 37.7-44.3, renal cortex 24.5-29.5, psoas muscle 44.0-49.4, subcutaneous fat -102.9 to -113.4 (two scanners); scanner-to-scanner differences are significant.

**KAMALIAN2016** -- Kamalian S, Lev MH, Gupta R (2016). Computed tomography imaging and angiography - principles. *Handb Clin Neurol* 135:3-20. DOI: 10.1016/B978-0-444-53485-9.00001-5. PMID: 27432657. URL: https://pubmed.ncbi.nlm.nih.gov/27432657/
  Supports: Neuroradiology review of CT principles (density discrimination of infarct, hemorrhage, brain tissue). Used as the neuroradiology convention source for GM/WM/hemorrhage HU; the abstract does not quote numbers (numeric ranges are textbook convention).

**WANG2018GWR** -- Wang GN, Chen XF, Lv JR, Sun NN, Xu XQ, Zhang JS (2018). The prognostic value of gray-white matter ratio on brain computed tomography in adult comatose cardiac arrest survivors. *J Chin Med Assoc* 81(7):599-604. DOI: 10.1016/j.jcma.2018.03.003. PMID: 29703517. URL: https://pubmed.ncbi.nlm.nih.gov/29703517/
  Supports: Abstract: gray/white matter attenuation ratio (GWR) thresholds ~1.18 (basal ganglia) in measured HU; supports that normal GM is only roughly 10-20 pct higher in HU than WM.

**LEV1999** -- Lev MH, Farkas J, Gemmete JJ, Hossain ST, Hunter GJ, Koroshetz WJ, Gonzalez RG (1999). Acute stroke: improved nonenhanced CT detection -- benefits of soft-copy interpretation by using variable window width and center level settings. *Radiology* 213(1):150-155. DOI: 10.1148/radiology.213.1.r99oc10150. PMID: 10540655. URL: https://pubmed.ncbi.nlm.nih.gov/10540655/
  Supports: Abstract: standard head window center 20 / width 80 HU; stroke window initially centered at 32 HU with width 8 HU, raising sensitivity 57 to 71 pct without loss of specificity.

**CASEY2015** -- Casey MB, Pearson GR, Perkins JD, Tremaine WH (2015). Gross, computed tomographic and histological findings in mandibular cheek teeth extracted from horses with clinical signs of pulpitis due to apical infection. *Equine Vet J* 47(5):557-567. DOI: 10.1111/evj.12315. PMID: 24975383. URL: https://pubmed.ncbi.nlm.nih.gov/24975383/
  Supports: Abstract (equine teeth, caveat species): cement, dentine and bone 550-2000 HU; pulp -400 to 500 HU; enamel > 2500 HU. Only quantitative published enamel vs bone HU found; human enamel value remains convention.

**SCHNEIDER1996** -- Schneider U, Pedroni E, Lomax A (1996). The calibration of CT Hounsfield units for radiotherapy treatment planning. *Phys Med Biol* 41(1):111-124. DOI: 10.1088/0031-9155/41/1/009. PMID: 8685250. URL: https://pubmed.ncbi.nlm.nih.gov/8685250/
  Supports: CT-number to tissue (density) calibration for radiotherapy including bone; used as convention source for the monotonic HU-density relation of bone. Numeric bone HU not verified from abstract.

**SCHNEIDER2000** -- Schneider W, Bortfeld T, Schlegel W (2000). Correlation between CT numbers and tissue parameters needed for Monte Carlo simulations of clinical dose distributions. *Phys Med Biol* 45(2):459-478. DOI: 10.1088/0031-9155/45/2/314. PMID: 10701515. URL: https://pubmed.ncbi.nlm.nih.gov/10701515/
  Supports: Stoichiometric CT number to tissue parameter calibration for human tissues incl. cortical bone; convention source for cortical bone HU. Numeric values not verified from abstract.

**COOLENS2003** -- Coolens C, Childs PJ (2003). Calibration of CT Hounsfield units for radiotherapy treatment planning of patients with metallic hip prostheses: the use of the extended CT-scale. *Phys Med Biol* 48(11):1591-1603. DOI: 10.1088/0031-9155/48/11/308. PMID: 12817940. URL: https://pubmed.ncbi.nlm.nih.gov/12817940/
  Supports: Abstract: the extended CT range can distinguish implant materials; physical dimensions to +/-2 mm by choosing per-material windowing; CT number depends on cross-section and other dense objects. The 3071 12-bit saturation figure is standard CT-scale convention, not quoted in the abstract.

**KATSURA2018** -- Katsura M, Sato J, Akahane M, Kunimatsu A, Abe O (2018). Current and novel techniques for metal artifact reduction at CT: practical guide for radiologists. *Radiographics* 38(2):450-461. DOI: 10.1148/rg.2018170102. PMID: 29528826. URL: https://pubmed.ncbi.nlm.nih.gov/29528826/
  Supports: Abstract: metal causes dark and bright streaks (photon starvation, beam hardening); MAR algorithms and high-keV virtual monochromatic dual-energy images reduce them.

**PREVRHAL1999** -- Prevrhal S, Engelke K, Kalender WA (1999). Accuracy limits for the determination of cortical width and density: the influence of object size and CT imaging parameters. *Phys Med Biol* 44(3):751-764. DOI: 10.1088/0031-9155/44/3/017. PMID: 10211808. URL: https://pubmed.ncbi.nlm.nih.gov/10211808/
  Supports: Abstract: cortical thickness error < 10 pct only if true thickness > 0.9 mm (standard kernel) / 0.7 mm (high-res kernel), ~ FWHM of the PSF; density accurate only above 2-3x FWHM (2.5 / 2 mm); vertebral shell CT assessment to be treated with caution.

**HANGARTNER2007** -- Hangartner TN (2007). Thresholding technique for accurate analysis of density and geometry in QCT, pQCT and microCT images. *J Musculoskelet Neuronal Interact* 7(1):9-16. DOI: none. PMID: 17396001. URL: https://pubmed.ncbi.nlm.nih.gov/17396001/
  Supports: Abstract: threshold for accurate geometric (edge) segmentation = 49 pct of the density difference between adjacent tissues (i.e. half-maximum); density threshold 95 pct of bone maximum. (The J Clin Densitom 2007 citation in the request could not be verified; this is the correct Hangartner 2007 paper.) No DOI in PubMed.

**TREECE2010** -- Treece GM, Gee AH, Mayhew PM, Poole KE (2010). High resolution cortical bone thickness measurement from clinical CT data. *Med Image Anal* 14(3):276-290. DOI: 10.1016/j.media.2010.01.003. PMID: 20163980. URL: https://pubmed.ncbi.nlm.nih.gov/20163980/
  Supports: Abstract: model-based estimate unbiased to 0.3 mm; errors -0.01 +/- 0.58 mm (0.3-4 mm) vs simple threshold 0.25 +/- 0.69 mm and a 50 pct relative threshold variant 0.90 +/- 0.92 mm; thresholding fails in the sub-millimetre range.

**BELDEN2003** -- Belden CJ, Weg N, Minor LB, Zinreich SJ (2003). CT evaluation of bone dehiscence of the superior semicircular canal as a cause of sound- and/or pressure-induced vertigo. *Radiology* 226(2):337-343. DOI: 10.1148/radiol.2262010897. PMID: 12563123. URL: https://pubmed.ncbi.nlm.nih.gov/12563123/
  Supports: Abstract: apparent dehiscence on 1.0 mm collimation in 18/100 control ears, but bone intact on 0.5 mm collimated CT in all 114 control ears; PPV rises 50 to 93 pct with 0.5 mm collimation: partial-volume loss of thin bone.

**SILVA1994** -- Silva MJ, Wang C, Keaveny TM, Hayes WC (1994). Direct and computed tomography thickness measurements of the human, lumbar vertebral shell and endplate. *Bone* 15(4):409-414. DOI: 10.1016/8756-3282(94)90817-6. PMID: 7917579. URL: https://pubmed.ncbi.nlm.nih.gov/7917579/
  Supports: Abstract: vertebral shell and endplate (age > 45) average thickness approximately 0.35 mm, < 0.5 mm, porous; clinical CT overestimates thickness by a factor of at least two.

**GOLD2004** -- Gold GE, Han E, Stainsby J, Wright G, Brittain J, Beaulieu C (2004). Musculoskeletal MRI at 3.0 T: relaxation times and image contrast. *AJR Am J Roentgenol* 183(2):343-351. DOI: 10.2214/ajr.183.2.1830343. PMID: 15269023. URL: https://pubmed.ncbi.nlm.nih.gov/15269023/
  Supports: Abstract: T1 of cartilage, muscle, synovial fluid, marrow and subcutaneous fat higher at 3.0 T than 1.5 T, T2 lower. Numeric table not retrievable; direction of change only.

**DEBAZELAIRE2004** -- de Bazelaire CMJ, Duhamel GD, Rofsky NM, Alsop DC (2004). MR imaging relaxation times of abdominal and pelvic tissues measured in vivo at 3.0 T: preliminary results. *Radiology* 230(3):652-659. DOI: 10.1148/radiol.2303021331. PMID: 14990831. URL: https://pubmed.ncbi.nlm.nih.gov/14990831/
  Supports: Abstract, 3.0 T mean T1/T2 (ms): liver 809/34, spleen 1328/61, kidney cortex 1142/76, medulla 1545/81, paravertebral muscle 898/29, L4 marrow 586/49, subcutaneous fat 382/68. Average T1 21 pct longer and T2 8 pct shorter than 1.5 T (liver, spleen, kidney, fat).

**JORDAN2013** -- Jordan CD, Saranathan M, Bangerter NK, Hargreaves BA, Gold GE (2013). Musculoskeletal MRI at 3.0 T and 7.0 T: a comparison of relaxation times and image contrast. *Eur J Radiol* 82(5):734-739. DOI: 10.1016/j.ejrad.2011.09.021. PMID: 22172536. URL: https://pubmed.ncbi.nlm.nih.gov/22172536/
  Supports: Table 3 and 4 (read from PMC3310288), 3.0 T T1/T2 ms: gastrocnemius muscle 1255.9/29.3, subcutaneous fat 403.8/48.3, femoral marrow 381.2/51.5, cartilage 1015.6/39.1, synovial fluid 2564.7/652.9.

**STANISZ2005** -- Stanisz GJ, Odrobina EE, Pun J, Escaravage M, Graham SJ, Bronskill MJ, Henkelman RM (2005). T1, T2 relaxation and magnetization transfer in tissue at 3T. *Magn Reson Med* 54(3):507-512. DOI: 10.1002/mrm.20605. PMID: 16086319. URL: https://pubmed.ncbi.nlm.nih.gov/16086319/
  Supports: Abstract: in vitro (animal) tissues; T1 increases significantly with field strength vs 1.5 T while T2 is similar. Numbers not used.

**WANSAPURA1999** -- Wansapura JP, Holland SK, Dunn RS, Ball WS (1999). NMR relaxation times in the human brain at 3.0 tesla. *J Magn Reson Imaging* 9(4):531-538. DOI: 10.1002/(sici)1522-2586(199904)9:4<531::aid-jmri4>3.0.co;2-l. PMID: 10232510. URL: https://pubmed.ncbi.nlm.nih.gov/10232510/
  Supports: Abstract: mean T1 at 3.0 T gray matter 1331 ms, white matter 832 ms. (The abstract T2 values are internally ambiguous and are not used.)

**BOJORQUEZ2017** -- Bojorquez JZ, Bricq S, Acquitter C, Brunotte F, Walker PM, Lalande A (2017). What are normal relaxation times of tissues at 3 T?. *Magn Reson Imaging* 35:69-80. DOI: 10.1016/j.mri.2016.08.021. PMID: 27594531. URL: https://pubmed.ncbi.nlm.nih.gov/27594531/
  Supports: Review: reported 3 T values vary widely (white matter T1 699-1735 ms; fat T2 41-371 ms), hence a +/- 25-30 pct uncertainty band on derived ratios.

**BOTTOMLEY1984** -- Bottomley PA, Foster TH, Argersinger RE, Pfeifer LM (1984). A review of normal tissue hydrogen NMR relaxation times and relaxation mechanisms from 1-100 MHz. *Med Phys* 11(4):425-448. DOI: 10.1118/1.595535. PMID: 6482839. URL: https://pubmed.ncbi.nlm.nih.gov/6482839/
  Supports: Compilation: T1 depends on tissue and frequency (T1 = A V^B), T2 mainly on tissue and nearly frequency independent. Basis for scaling T2 as field independent and for tissue-type ordering.

**SHINOHARA2014** -- Shinohara RT, Sweeney EM, Goldsmith J, Shiee N, Mateen FJ, Calabresi PA, Jarso S, Pham DL, Reich DS, Crainiceanu CM (2014). Statistical normalization techniques for magnetic resonance imaging. *Neuroimage Clin* 6:9-19. DOI: 10.1016/j.nicl.2014.08.008. PMID: 25379412. URL: https://pubmed.ncbi.nlm.nih.gov/25379412/
  Supports: Proposes WhiteStripe: biologically motivated normalization to normal-appearing white matter intensity; supports white-matter-referenced normalization of MR intensities.

**REICHERT2005** -- Reichert ILH, Robson MD, Gatehouse PD, He T, Chappell KE, Holmes J, Girgis S, Bydder GM (2005). Magnetic resonance imaging of cortical bone with ultrashort TE pulse sequences. *Magn Reson Imaging* 23(5):611-618. DOI: 10.1016/j.mri.2005.02.017. PMID: 16051035. URL: https://pubmed.ncbi.nlm.nih.gov/16051035/
  Supports: Abstract: cortical bone gives no signal at routine TE; UTE (TE 0.07-0.08 ms) shows signal; adult T1 140-260 ms, T2* 0.42-0.50 ms.

**DU2010** -- Du J, Carl M, Bydder M, Takahashi A, Chung CB, Bydder GM (2010). Qualitative and quantitative ultrashort echo time (UTE) imaging of cortical bone. *J Magn Reson* 207(2):304-311. DOI: 10.1016/j.jmr.2010.09.013. PMID: 20980179. URL: https://pubmed.ncbi.nlm.nih.gov/20980179/
  Supports: Abstract: tibial cortical bone at 3 T mean T1 223 ms, T2* 390 us; bone water 21.7-23.3 pct.

**ROBSON2003** -- Robson MD, Gatehouse PD, Bydder M, Bydder GM (2003). Magnetic resonance: an introduction to ultrashort TE (UTE) imaging. *J Comput Assist Tomogr* 27(6):825-846. DOI: 10.1097/00004728-200311000-00001. PMID: 14600447. URL: https://pubmed.ncbi.nlm.nih.gov/14600447/
  Supports: Review: tissues with short-T2 components (cortical bone, tendons, ligaments, menisci, periosteum) give no signal on conventional sequences but high signal with UTE.

**KUGEL2001** -- Kugel H, Jung C, Schulte O, Heindel W (2001). Age- and sex-specific differences in the 1H-spectrum of vertebral bone marrow. *J Magn Reson Imaging* 13(2):263-268. DOI: 10.1002/1522-2586(200102)13:2<263::aid-jmri1038>3.0.co;2-m. PMID: 11169833. URL: https://pubmed.ncbi.nlm.nih.gov/11169833/
  Supports: Abstract: vertebral marrow proton fat fraction 24 pct (age 11-20) rising to 54 pct (>= 61 y); lower in women than men (largest 12 pct at 31-50 y). 1.5 T PRESS.

**GRIFFITH2005** -- Griffith JF, Yeung DKW, Antonio GE, Lee FKH, Hong AWL, Wong SYS, Lau EMC, Leung PC (2005). Vertebral bone mineral density, marrow perfusion, and fat content in healthy men and men with osteoporosis: dynamic contrast-enhanced MR imaging and MR spectroscopy. *Radiology* 236(3):945-951. DOI: 10.1148/radiol.2363041425. PMID: 16055699. URL: https://pubmed.ncbi.nlm.nih.gov/16055699/
  Supports: Abstract: vertebral marrow fat content 50.5 pct (normal BMD), 55.7 pct (osteopenia), 58.2 pct (osteoporosis) in men mean age 73.

**BAUM2012** -- Baum T, Yap SP, Karampinos DC, Nardo L, Kuo D, Burghardt AJ, Masharani UB, Schwartz AV, Li X, Link TM (2012). Does vertebral bone marrow fat content correlate with abdominal adipose tissue, lumbar spine bone mineral density, and blood biomarkers in women with type 2 diabetes mellitus?. *J Magn Reson Imaging* 35(1):117-124. DOI: 10.1002/jmri.22757. PMID: 22190287. URL: https://pubmed.ncbi.nlm.nih.gov/22190287/
  Supports: Abstract: L1-L3 marrow fat content 67.5 +/- 6.1 pct (controls) and 69.3 +/- 7.5 pct (T2DM), postmenopausal women; inversely correlated with vBMD.

**RADIOPAEDIA_WINDOWING** -- Radiopaedia contributors (2024). Windowing (CT) (Radiopaedia reference article). *Radiopaedia.org* . DOI: none. PMID: none. URL: https://radiopaedia.org/articles/windowing-ct
  Supports: Lists brain W80/L40, stroke W8/L32, subdural W130/L50, temporal bone W2800/L600 (alt W4000/L700), lung W1500/L-600, bone W1800/L400, mediastinum W350/L50, liver W150/L30. Read via search-result summary only (the page itself returned HTTP 402); no PMID/DOI.

**WEBB2020** -- Webb WR, Brant WE, Major NM (2020). Fundamentals of Body CT (textbook, W. R. Webb, W. E. Brant, N. M. Major), 5th ed.. *Elsevier* . DOI: none. PMID: none. URL: none
  Supports: Standard textbook for abdomen (about W400/L40), mediastinum and lung windows. Cited as convention; page-level numbers were not verified here.


## Values without a published source

- Air/skin boundary (-500 HU), metal threshold (> 2500-3000 HU), -910 HU lung: convention / local calibration.
- Brain GM/WM absolute HU, acute hemorrhage 50-90 HU, CSF 0-20 HU, CTA 150-500 HU, calcification 130 HU: convention.
- Human dental enamel HU: only equine data; local calibration.
- 1.5 T relaxation times: derived from 3 T; brain T2, CSF, disc, tendon relaxation and all PD values: convention estimates.
- Long-bone diaphyseal cortex 2-6 mm: convention.
- Webb textbook and Radiopaedia window values not read from page text directly.
