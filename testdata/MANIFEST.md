# Test data manifest

Public, de-identified DICOM samples for viewer testing. Everything here is git-ignored except this file and README.md.
Re-create with `python3 tools/fetch_testdata.py` (dataset table: `tools/testdata_items.json`, kept consistent with this file;
the script verifies the per-series content sha256 listed below). Date downloaded for all entries: 2026-12-10.

Verification done: every file has the 'DICM' preamble at byte 128 (checked at download time by the script); file counts match the
TCIA series image counts; SOP Class UID and Transfer Syntax were read from a tiny header parser (see per-entry details).
Study dates in TCIA data are shifted by the data providers (de-identification). Directory layout for TCIA items:
`testdata/<alias>/sNN_<last 8 chars of SeriesInstanceUID>/*.dcm`.
Hash definition (TCIA items): sha256 over the newline-joined, sorted list of per-file sha256 values of a series.

## Summary table

| alias | mod | region | contrast | scanner | content | transfer syntax | size | source | license |
|---|---|---|---|---|---|---|---|---|---|
| ct_head_01 | CT | Head | none (CT HEAD W/O CONT) | GE MEDICAL SYSTEMS LightSpeed VCT | 2 series / 322 files | Explicit VR LE | 170.3 MB | TCIA VAREPOP-APOLLO | CC BY 4.0 |
| ct_chest_01 | CT | Chest | not recorded (LIDC diagnostic CT) | GE MEDICAL SYSTEMS LightSpeed16 | 1 series / 209 files | Explicit VR LE | 110.0 MB | TCIA LIDC-IDRI | CC BY 3.0 |
| ct_abdpelvis_contrast_01 | CT | Abdomen/pelvis | IV contrast (portal venous) + oral | ? | 1 series / 185 files | Implicit VR LE | 97.2 MB | TCIA Pancreas-CT | CC BY 3.0 |
| ct_foot_01 | CT | Extremity (foot) | none/unknown | TOSHIBA Aquilion | 2 series / 166 files | Explicit VR LE | 87.6 MB | TCIA CMB-MEL | CC BY 4.0 |
| ct_hip_implant_01 | CT | Pelvis/hip | none | Philips Brilliance Big Bore | 1 series / 158 files | Implicit VR LE | 83.2 MB | TCIA Prostate-Anatomical-Edge-Cases | CC BY 4.0 |
| ct_wholebody_01 | CT | Whole body | IV contrast (venous) | SIEMENS Biograph128 | 1 series / 374 files | Explicit VR LE | 197.6 MB | TCIA FDG-PET-CT-Lesions | CC BY 4.0 |
| ct_cspine_01 | CT | Cervical spine | unknown (CT C Spine; "SPINE" series without contrast label) | TOSHIBA Aquilion | 3 series / 286 files | Explicit VR LE | 180.3 MB | TCIA CMB-MEL | CC BY 4.0 |
| mr_brain_01 | MR | Brain | pre and post gadolinium | SIEMENS Espree | 9 series / 425 files | Explicit VR LE | 97.3 MB | TCIA ACRIN-NSCLC-FDG-PET | CC BY 3.0 |
| mr_knee_01 | MR | Knee | none | GE MEDICAL SYSTEMS SIGNA EXCITE | 2 series / 96 files | Implicit VR LE | 12.8 MB | TCIA Soft-tissue-Sarcoma | CC BY 3.0 |
| mr_shoulder_01 | MR | Shoulder | pre and post gadolinium | GE MEDICAL SYSTEMS DISCOVERY MR750w | 10 series / 296 files | Explicit VR LE | 122.1 MB | TCIA CMB-MML | CC BY 4.0 |
| mr_prostate_01 | MR | Prostate/pelvis | DCE (gadolinium) | SIEMENS Skyra | 64 series / 1080 files | Explicit VR LE | 50.8 MB | TCIA PROSTATEx | CC BY 3.0 |
| mr_abd_dixon_01 | MR | Abdomen | Dixon series pre-contrast | SIEMENS Skyra | 6 series / 437 files | Explicit VR LE | 86.2 MB | TCIA CPTAC-PDA | CC BY 4.0 |
| mr_cspine_01 | MR | Cervical spine | pre and post gadolinium | SIEMENS Aera | 9 series / 221 files | Explicit VR LE | 88.6 MB | TCIA CMB-MML | CC BY 4.0 |
| mr_tspine_01 | MR | Thoracic spine | pre and post gadolinium | Philips Ingenia Ambition X | 9 series / 305 files | Explicit VR LE | 107.6 MB | TCIA CMB-MML | CC BY 4.0 |
| mr_breast_01 | MR | Breast | DCE (gadolinium) | SIEMENS Avanto | 5 series / 492 files | Explicit VR LE | 143.1 MB | TCIA TCGA-BRCA | CC BY 3.0 |
| enh_ct_01 | CT | n/a (test) | n/a | various test files | 1 files | Explicit VR LE | 1.1 MB | GitHub pydicom/pydicom-data @ abc42b90985fb6cf385aa4af766d2c9c94a257a4 | MIT |
| enh_mr_01 | MR | n/a (test) | n/a | various test files | 5 files | Explicit VR LE, JPEG 2000 Lossless, JPEG-LS Lossless, RLE Lossless | 0.3 MB | GitHub pydicom/pydicom-data @ abc42b90985fb6cf385aa4af766d2c9c94a257a4 | MIT |
| codec_pydicom_data_01 | CT/MR/US | n/a (test) | n/a | various test files | 10 files | Explicit VR LE, JPEG 2000, JPEG 2000 Lossless, JPEG Baseline, JPEG Lossless SV1, JPEG-LS Lossless, RLE Lossless | 9.7 MB | GitHub pydicom/pydicom-data @ abc42b90985fb6cf385aa4af766d2c9c94a257a4 | MIT |
| codec_pydicom_01 | CT/MR/other | n/a (test) | n/a | various test files | 9 files | Explicit VR LE, JPEG 2000, JPEG 2000 Lossless, JPEG Baseline, JPEG Extended, JPEG-LS Lossless, RLE Lossless | 0.1 MB | GitHub pydicom/pydicom @ 1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46 | MIT |

Total size on disk: 1.65 GB (19 entries)

## Per-entry details

### ct_head_01 -- Head CT, non-contrast (bone + standard kernels)

- Modality / region: CT / Head; contrast: none (CT HEAD W/O CONT)
- Scanner: GE MEDICAL SYSTEMS LightSpeed VCT
- Content: 2 series, 322 files; size on disk 170.3 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x322
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection VAREPOP-APOLLO
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/ghkn-md15
- Required citation: The Research for Precision Oncology Program and the Applied Proteogenomics Organizational Learning and Outcomes (APOLLO) Research Network. (2024). VA Research Precision Oncology Program - APOLLO (VAREPOP-APOLLO) (Version 3) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/ghkn-md15
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: AP-LCEW; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.168108118750662997610190426145248131156 (study date is de-identification shifted: 1975-11-15)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=VAREPOP-APOLLO
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_67164111 | 1.3.6.1.4.1.14519.5.2.1.243333892499279682781696998071567164111 | Bone thins | 257 | 010ac8f206dfc5eeb1018cc53910d8193231442f84bce40a6e1fcb39a15fec7e | 15cc021519fedc7aafbe3e07f7645b9b78c9671b7ba4e717291662e8c71ff767
  - s02_33802161 | 1.3.6.1.4.1.14519.5.2.1.329630858878417990791392058024133802161 | 2.5 STD. ALG | 65 | 18b2804c36792828256896ead4ecca60ee0326bfd41038b40aac69fae81e88bb | e6a218b2a8ed49a5efa6bf4a74183561d3da7419000e6ef12ea576984b4f95bd

### ct_chest_01 -- Chest CT with lung nodules (lung window)

- Modality / region: CT / Chest; contrast: not recorded (LIDC diagnostic CT)
- Scanner: GE MEDICAL SYSTEMS LightSpeed16
- Content: 1 series, 209 files; size on disk 110.0 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x209
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection LIDC-IDRI
- License: Creative Commons Attribution 3.0 Unported (CC BY 3.0) <https://creativecommons.org/licenses/by/3.0/>
- Collection DOI: https://doi.org/10.7937/K9/TCIA.2015.LO9QL9SX
- Required citation: Armato III, S. G., McLennan, G., Bidaut, L., McNitt-Gray, M. F., Meyer, C. R., Reeves, A. P., Zhao, B., Aberle, D. R., Henschke, C. I., Hoffman, E. A., Kazerooni, E. A., MacMahon, H., Van Beeke, E. J. R., Yankelevitz, D., Biancardi, A. M., Bland, P. H., Brown, M. S., Engelmann, R. M., Laderach, G. E., Max, D., Pais, R. C., Qing, D. P. Y., Roberts, R. Y., Smith, A. R., Starkey, A., Batra, P., Caligiuri, P., Farooqi, A., Gladish, G. W., Jude, C. M., Munden, R. F., Petkovska, I., Quint, L. E., Schwartz, L. H., Sundaram, B., Dodd, L. E., Fenimore, C., Gur, D., Petrick, N., Freymann, J., Kirby, J., Hughes, B., Casteele, A. V., Gupte, S., Sallam, M., Heath, M. D., Kuhn, M. H., Dharaiya, E., Burns, R., Fryd, D. S., Salganicoff, M., Anand, V., Shreter, U., Vastagh, S., Croft, B. Y., Clarke, L. P. (2015). The Lung Image Database Consortium (LIDC) and Image Database Resource Initiative (IDRI): A completed reference database of lung nodules on CT scans [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/K9/TCIA.2015.LO9QL9SX
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: LIDC-IDRI-0015; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.6279.6001.231462296937187240061810311146 (study date is de-identification shifted: 2000-01-01)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=LIDC-IDRI
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_60828223 | 1.3.6.1.4.1.14519.5.2.1.6279.6001.227962600322799211676960828223 |  | 209 | 0ef6086dedec90137460c1ee9325ecd7fb2cae78b50b1dfb15cef26a5a3e1161 | e934c751fd72ab3d58940f4e5f9ba045720f61821db37477d754836519977ba0

### ct_abdpelvis_contrast_01 -- Abdomen CT, portal-venous IV + oral contrast

- Modality / region: CT / Abdomen/pelvis; contrast: IV contrast (portal venous) + oral
- Scanner: ?
- Content: 1 series, 185 files; size on disk 97.2 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x185
- Transfer syntax(es): Implicit VR LE (1.2.840.10008.1.2)
- Source: TCIA collection Pancreas-CT
- License: Creative Commons Attribution 3.0 Unported (CC BY 3.0) <https://creativecommons.org/licenses/by/3.0/>
- Collection DOI: https://doi.org/10.7937/K9/TCIA.2016.tNB1kqBU
- Required citation: Roth, H., Farag, A., Turkbey, E. B., Lu, L., Liu, J., & Summers, R. M. (2016). Data From Pancreas-CT (Version 2) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/K9/TCIA.2016.tNB1kqBU
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: PANCREAS_0051; StudyInstanceUID: 1.2.826.0.1.3680043.2.1125.1.26661117508834397948676763221432807 (study date is de-identification shifted: 2015-11-24)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=Pancreas-CT
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_76486048 | 1.2.826.0.1.3680043.2.1125.1.77419915248783746629465382576486048 | Pancreas | 185 | 3176847a8293ed47fc94ce875c8809145add7c764043aed838d6a983528f71cd | ef868c58a8c98c255f1f78affbe5d68f370d06d137ef6fb6c1cc49fe6752bdd1

### ct_foot_01 -- Right foot CT (bone and soft-tissue kernels)

- Modality / region: CT / Extremity (foot); contrast: none/unknown
- Scanner: TOSHIBA Aquilion
- Content: 2 series, 166 files; size on disk 87.6 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x166
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection CMB-MEL
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/gwsp-wh72
- Required citation: Cancer Moonshot Biobank. (2022). Cancer Moonshot Biobank - Melanoma Collection (CMB-MEL) (Version 12) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/gwsp-wh72
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: MSB-01206; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.1.13928766702774483935664048170676161527 (study date is de-identification shifted: 1959-11-27)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=CMB-MEL
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_63697198 | 1.3.6.1.4.1.14519.5.2.1.1.19721033482203527319428560825963697198 | BONE Bone Axial 3.0 | 83 | 0c06ed4118a9dac4f315ae91f74484d690adbc93691aa5fd19b3e403499e5c1a | cb4e3101e5ac4d116a970c6093690be8f25ee24dff2884a13e843acfc7f1c6a6
  - s02_17135663 | 1.3.6.1.4.1.14519.5.2.1.1.29862963411255846137949267336417135663 | SOFT TISSUE Sft Tissue Axial 3.0 | 83 | 6f6414b76885c9d2729773e2174ef5ef74e83ca49e71c31983c0cc69f0b3fef2 | ac7bcc23e34fc9d3f8ff0231f677ca2d74f5e06918703bd35f108d6b874d6b14

### ct_hip_implant_01 -- Pelvis CT with unilateral hip prosthesis (metal artifact)

- Modality / region: CT / Pelvis/hip; contrast: none
- Scanner: Philips Brilliance Big Bore
- Content: 1 series, 158 files; size on disk 83.2 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x158
- Transfer syntax(es): Implicit VR LE (1.2.840.10008.1.2)
- Source: TCIA collection Prostate-Anatomical-Edge-Cases
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/QSTF-ST65
- Required citation: Thompson, R. F., Kanwar, A., Merz, B., Cohen, E., Fisher, H., Rana, S., Claunch, C., & Hung, A. (2023). Stress-Testing Pelvic Autosegmentation Algorithms Using Anatomical Edge Cases (Prostate Anatomical Edge Cases) (Version 1) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/QSTF-ST65 ; related paper DOI 10.1016/j.phro.2023.100413
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: Prostate-AEC-012; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.334597208073544627349732168006485587903 (study date is de-identification shifted: 1994-02-09)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=Prostate-Anatomical-Edge-Cases
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_59876024 | 1.3.6.1.4.1.14519.5.2.1.17177149853421450983152252638359876024 | Pelvis | 158 | a42a8f294b2d30079bcf959758a2595d070217a75e5e4eef248105e4ffdb0013 | 99044f023fe7a57fd1c5fb2e97456bda36797b8ec1868dba63c74de009c2a6f8
- Note: Prostate-AEC-012: dense metal prosthesis with streak artifacts (verified by visual check of a slice and by >2500 HU voxel counts).

### ct_wholebody_01 -- Whole-body PET-CT, CT series only (skull base to thigh, IV contrast)

- Modality / region: CT / Whole body; contrast: IV contrast (venous)
- Scanner: SIEMENS Biograph128
- Content: 1 series, 374 files; size on disk 197.6 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x374
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection FDG-PET-CT-Lesions
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/gkr0-xv29
- Required citation: Gatidis S, Kuestner T. (2022). A whole-body FDG-PET/CT dataset with manually annotated tumor lesions (FDG-PET-CT-Lesions) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/gkr0-xv29
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: PETCT_8c5d99b459; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.4219.6651.820523851698863239722395616657 (study date is de-identification shifted: 2007-05-04)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=FDG-PET-CT-Lesions
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_86959377 | 1.3.6.1.4.1.14519.5.2.1.12398948161424845320172562699386959377 | GK p.v.3 s | 374 | eaca7ad2c07139ae5a1d97fe7a50bc2cb8cfbfe7fe49e92ef0559b17e62eba08 | 214180984e7d1a3876de136c1a1c4c155dd3bd4cbc1020c14bb631c8e0d1f732

### ct_cspine_01 -- Cervical spine CT (2 mm; bone axial + standard axial + bone sagittal)

- Modality / region: CT / Cervical spine; contrast: unknown (CT C Spine; "SPINE" series without contrast label)
- Scanner: TOSHIBA Aquilion
- Content: 3 series, 286 files; size on disk 180.3 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x286
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection CMB-MEL
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/gwsp-wh72
- Required citation: Cancer Moonshot Biobank. (2022). Cancer Moonshot Biobank - Melanoma Collection (CMB-MEL) (Version 12) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/gwsp-wh72
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: MSB-04432; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.1.21473352396675136496442962836744541272 (study date is de-identification shifted: 1959-12-12)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=CMB-MEL
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_47818041 | 1.3.6.1.4.1.14519.5.2.1.1.10759155396641945674831905712647818041 | Bone 2.0 Sagittal Sagittal | 78 | 60e1366df8f23bdb0987b9312e571f7cae858a24ddeb0e5bb0d562a0f5ce6624 | e9e675b9a9bba850c59274eb9c5023ca78c184a1197fff8f7aaf4fd83d81e2c8
  - s02_80349831 | 1.3.6.1.4.1.14519.5.2.1.1.26092369377786143422340082130680349831 | Spine 2.0  Axial | 104 | acb8e42887ffd566b0232af55fdd0343cb3255c761b47a9fbff3240120ffc6ba | 0bfbe74fb765aa90039b5a4256e776959f6746dff2007f6861bda06819c7c245
  - s03_40253548 | 1.3.6.1.4.1.14519.5.2.1.1.32914051082730965149691695218840253548 | Bone 2.0  Axial | 104 | 17c75b158e6d176ed7e27590e342600e7a36f81cc1fa0da619df1fcf35eb6cdb | 1037b99450f7206fca1dde4d35e44350514d20b4e4aedeb9bbc7bae19bc8e996

### mr_brain_01 -- Brain MRI multi-sequence (T1, T2, FLAIR, T1 post, GRE, DWI/ADC)

- Modality / region: MR / Brain; contrast: pre and post gadolinium
- Scanner: SIEMENS Espree
- Content: 9 series, 425 files; size on disk 97.3 MB
- SOP classes: MR Image (1.2.840.10008.5.1.4.1.1.4) x425
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection ACRIN-NSCLC-FDG-PET
- License: Creative Commons Attribution 3.0 Unported (CC BY 3.0) <https://creativecommons.org/licenses/by/3.0/>
- Collection DOI: https://doi.org/10.7937/tcia.2019.30ilqfcl
- Required citation: Kinahan, P., Muzi, M., Bialecki, B., Herman, B., & Coombs, L. (2019). Data from the ACRIN 6668 Trial NSCLC-FDG-PET (Version 2) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/tcia.2019.30ilqfcl
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: ACRIN-NSCLC-FDG-PET-099; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.7009.2403.253232882300580205817487675971 (study date is de-identification shifted: 1959-12-27)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=ACRIN-NSCLC-FDG-PET
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_60396232 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.173168543693089718671760396232 | AXIAL DIFFUSION 3MM | 169 | 1ad97b4ed933348634b5d50d79b44ca48e44840d6df92f510218c0499bee1ce7 | 7bbb23da97265b30c7f3483bd9e4bba20498f9052316bb7381bd085048f76a4a
  - s02_17991202 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.315493461599909331206017991202 | AX T1 POST FS | 28 | 641b5bb3a464bbe0aebdc0ccd6137c0210cc3f5f325358c687755de75cd60600 | 16a25c36a26bc01b8a5c7f3cc2bb84604ae9f1b97dfa40bd6138fb527578df6d
  - s03_65742350 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.329086580059504263013465742350 | AXIAL T2 | 28 | c8a417137a6236addf2fdd5323193be9495f2b6ac4abac143972cc011faeed9a | 752c916e199cbecf338bc5ba230553794778e9d3638a9c8378ceb831d4c21e41
  - s04_69462077 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.207690514558223094051469462077 | AXIAL DIFFUSION 3MM_ADC | 48 | 75c9286faaa7594a45f3f110db11413a9104a65cbedda1602634a112bb048ee3 | 4582c5beb5755c955ec0a6b35e10f622ff26dfc7f31d55fd95d1a438600e9041
  - s05_77952086 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.304321806217307448094577952086 | AXIAL GRE | 28 | 7e2e3b0241cc93ab43be859e99b610ba92efd228fac8a1acdeef19906727c87a | 5de96447365933fba20fe8a9fce3f5d50914cc750310bfe083b3c9dfa1f4bacc
  - s06_83327289 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.270826841206762931498183327289 | AXIAL FLAIR | 28 | 75630d491c1983a20f97c9a370293915f90c01bdd32640a0186197e6205c2fd1 | ac419b4b684b2b94b7a23dd8deda8dae29a19c9681831fd848ad4acbfef6f2a1
  - s07_90071203 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.363359237027027485077590071203 | AX T1 | 28 | 7584e49ad98de7e793aeb290f922a83a4eb0212f10682ae2a8535c20a4f4807c | d0592faf4bcecef31bc90fa36736af551796c73d6a1870e19d8c4f36815e8d48
  - s08_43682590 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.170855288003493623861643682590 | CORONAL T1 POST | 32 | acd20a88ce514889b8d525fd5018acc6117a352a63033073455e48d894d2054d | 4cf3c73c488be770e83f0ec737815a7dbae3081802dc26e05aada583241a0219
  - s09_59179899 | 1.3.6.1.4.1.14519.5.2.1.7009.2403.310634970378469586902859179899 | T1 SAG | 36 | 000fe35b2da5ff10b2da2cafdc0101281547163dee8fda1236359908e741e7e3 | a496076ab0987f7d6d046d93e28a256711f197ac791ebcfb4dc9da66ac85b428

### mr_knee_01 -- Knee MRI, axial T1 and T2 fat-sat (small; no multi-planar knee protocol found)

- Modality / region: MR / Knee; contrast: none
- Scanner: GE MEDICAL SYSTEMS SIGNA EXCITE
- Content: 2 series, 96 files; size on disk 12.8 MB
- SOP classes: MR Image (1.2.840.10008.5.1.4.1.1.4) x96
- Transfer syntax(es): Implicit VR LE (1.2.840.10008.1.2)
- Source: TCIA collection Soft-tissue-Sarcoma
- License: Creative Commons Attribution 3.0 Unported (CC BY 3.0) <https://creativecommons.org/licenses/by/3.0/>
- Collection DOI: https://doi.org/10.7937/K9/TCIA.2015.7GO2GSKS
- Required citation: Vallieres, M., Freeman, C. R., Skamene, S. R., & El Naqa, I. (2015). A radiomics model from joint FDG-PET and MRI texture features for the prediction of lung metastases in soft-tissue sarcomas of the extremities (Soft-tissue-Sarcoma) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/K9/TCIA.2015.7GO2GSKS
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: STS_051; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.5168.1900.131104785401186633385777573575 (study date is de-identification shifted: 1999-10-24)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=Soft-tissue-Sarcoma
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_31058403 | 1.3.6.1.4.1.14519.5.2.1.5168.1900.292858446636552191351331058403 | AXIAL  T1- RESEARCH | 48 | b25f386ddf7478926bfe57beed637be0259108703843b447685162c9c5037173 | a1361902fe791bfd1409c6f1f731e1db0f3d14b7a7739e997fd0294033f0ec36
  - s02_01590143 | 1.3.6.1.4.1.14519.5.2.1.5168.1900.149458915691031472499901590143 | AXIAL  FSE T2 FATSAT - RESEARCH | 48 | 75e32e851d7b0f95f916359ca58cdda80243fc9785038a5513c83643b575a68e | 2d5ce89d37aaabf29205123c1064cb80872e4fe154c3439775462233bae313a0

### mr_shoulder_01 -- Left shoulder MRI (PD, PD FS, T1, T1 FS pre/post; axial, coronal, sagittal)

- Modality / region: MR / Shoulder; contrast: pre and post gadolinium
- Scanner: GE MEDICAL SYSTEMS DISCOVERY MR750w
- Content: 10 series, 296 files; size on disk 122.1 MB
- SOP classes: MR Image (1.2.840.10008.5.1.4.1.1.4) x296
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection CMB-MML
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/szkb-sw39
- Required citation: Cancer Moonshot Biobank. (2022). Cancer Moonshot Biobank - Multiple Myeloma Collection (CMB-MML) (Version 11) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/szkb-sw39
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: MSB-08799; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.1.11139536599188772869884777884049069054 (study date is de-identification shifted: 1960-01-02)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=CMB-MML
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_62122998 | 1.3.6.1.4.1.14519.5.2.1.1.20056143521468134839583319169062122998 | Left 3-PLANE LOC | 29 | 9f39cd9425dac29e4f1380732cb445eb16b6fc99bd8b2baf8ed700ed196eec55 | 0551832c2b3be1176b617f1ad14d8db1080a348837c34d103737d32324fdb9dc
  - s02_88824917 | 1.3.6.1.4.1.14519.5.2.1.1.21986184562482151719959380228788824917 | AX PD FS | 31 | 7b5a3dab708ada84be02fd9fb1e599839db53898935623be95f353e5218fc37a | 128b1db1b275a7e87dad1cca7afafa59833f9ed8fa71ba928af80b304f8daf27
  - s03_51726918 | 1.3.6.1.4.1.14519.5.2.1.1.10219403630482890987482785304951726918 | COR PD FS | 27 | 484e5d17aec52c057a0b5c2a772f707334e907bb7ba76b761afe43a84bf0cc9e | a48afd856d27ccd615d4bb0bb40f56c30ba40ded4b795bf63bea759fdb31987b
  - s04_96525812 | 1.3.6.1.4.1.14519.5.2.1.1.18346557788252555451484974229396525812 | COR PD | 27 | f8e2c9dc93c859799cd226afd0227295b83792a7e4cb925b135c51f00ce9efe7 | af618494fa6274f07ee2713c74dcf8398c8cb4c760f02ede51dc98c8bd9796b9
  - s05_00055101 | 1.3.6.1.4.1.14519.5.2.1.1.22180870605221813223261100007100055101 | AX PD FS | 31 | dc61c64b04d1c2314d270dca6bec94f85c7f93a6c83fbcbd88de92ed922c324a | 30161774ee5f6ae4231372279830a4a548976f96bba32bc49269b1dc7dbbd0e1
  - s06_00147203 | 1.3.6.1.4.1.14519.5.2.1.1.70876854636219276568094806732100147203 | SAG PD FS | 31 | 14ecf90f9de5ae23ce43c8e5c794a40f88849da07df1900398c0cb3a15601f28 | 8ae18f361bd3b075318c820be0884076faf2618a22a1f9d6e2188baece3197f4
  - s07_49389495 | 1.3.6.1.4.1.14519.5.2.1.1.19512375603646222670486871141349389495 | SAG T1 | 31 | 833b88be85a3e4c17e9422ab5b5cde05f9fceeceecc4be1c3a0ca56f76b3c846 | f74724ce8df86ab46340ce9421d42c34d935dc6192fc55ae1c68611b8aade1a5
  - s08_27884512 | 1.3.6.1.4.1.14519.5.2.1.1.24567678187696588719988013254927884512 | AX T1 PRE FS | 31 | ddb73d6d155fd0b7f2fe2d6a164260b31532960c8e6e556fe28632a75af4e14d | 8460593544cbc84b927de4194b9e9424fd9f34c278a76b027199346f7feadd32
  - s09_07518554 | 1.3.6.1.4.1.14519.5.2.1.1.22090121045174904779389938744907518554 | AX T1 POST FS | 31 | 91f3f4a2e6f734011bfb1f07868716ccf2e3e9649553cc1d1c53f502c4d51601 | 263f1ffdca6f7ccb6d05981dc876a4d4f13198e0a17578bdba58e70ebd1e074d
  - s10_62052266 | 1.3.6.1.4.1.14519.5.2.1.1.9465797357576375284601131266662052266 | COR T1 POST FS | 27 | 76395ef92125b360fdf2363eedb9e0f0cc8d0ffdb3844c0b37c3ec11ecb7f66f | 838ea229bd4f2e1d7dc660fd3bc0cfb865e07720439db5bbe3f1738a78fd7f58

### mr_prostate_01 -- Prostate MRI (T2 tra/sag/cor, DWI, ADC, DCE)

- Modality / region: MR / Prostate/pelvis; contrast: DCE (gadolinium)
- Scanner: SIEMENS Skyra
- Content: 64 series, 1080 files; size on disk 50.8 MB
- SOP classes: MR Image (1.2.840.10008.5.1.4.1.1.4) x1080
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection PROSTATEx
- License: Creative Commons Attribution 3.0 Unported (CC BY 3.0) <https://creativecommons.org/licenses/by/3.0/>
- Collection DOI: https://doi.org/10.7937/K9TCIA.2017.MURS5CL
- Required citation: Litjens, G., Debats, O., Barentsz, J., Karssemeijer, N., & Huisman, H. (2017). SPIE-AAPM PROSTATEx Challenge Data (Version 2) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/K9TCIA.2017.MURS5CL
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: ProstateX-0100; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.7311.5101.160597034171638402654689737915 (study date is de-identification shifted: 2012-01-05)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=PROSTATEx
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_58171117 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.682473132504360229848858171117 | t2_tse_sag | 19 | 8fa9a70ae53105af1b720174cb889fad9b7db2fbdd9950870b2b1f8370c2bc28 | ef2abee124b1c6b8c09588196fc4e6c10bcab5f146d01586ac97465c8ddf0c8e
  - s02_98118607 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.239824834802999104316898118607 | t2_tse_cor | 17 | 08f8bef4c45d0e437cbf31201089022f0d4d8ebb5ce32695eb43be721d98f9a2 | cd36b50ec5553c7295f402b7c16fa5d908faee045414592e5f9c6ebad2dad142
  - s03_98487309 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.937831815028124449735398487309 | t2_tse_tra | 21 | 55295a81db512c902f40ddf31dcacb0f77a17929f275b0a116f54a75e4d5ee00 | 18a3c4c732ed127aaa577ba733956e2e90a0f4c89232ca1d2d3ad876eb638633
  - s04_42542695 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.307837865920624618668542542695 | ep2d_diff_tra_DYNDIST | 57 | 2ae60c0244f1383ffe9dbf9390acb499c636f3be88c2d3644a026cdf5c3f5efd | 19bfa9e79041eba7f11dfd0beebf7621b32e9a6696c10ce5ea8402ccb39ceb5d
  - s05_51596944 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.224833774608352469632451596944 | ep2d_diff_tra_DYNDIST_ADC | 19 | 783f9386ab66e9212be05c4f7dca4546ed1135a5c9fe74cff454f22e7f6d35a1 | a597c94a4537ef0feb5c938aae28221ccc0012e53593cbc8c75ee7f40d266f07
  - s06_22588508 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.108271973700564384967022588508 | ep2d_diff_tra_DYNDISTCALC_BVAL | 19 | 541da0a988e54311a3ca74f3642ecbca2e8e511da4ca6cde0f36eb18fe76b07a | ece016e27155f395c95086b2da8842ac018ae77ed55e434289b253e38c469628
  - s07_74611589 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.152575275004614755146974611589 | tfl_3d PD ref_tra_1.5x1.5_t3 | 16 | 8cf43bf46030341c078ecd71889d730365125347e4a011eaeaf1b1e913efdb83 | f51708af80dbe0bb256e0854080392f9a9303849ca51c82bb40fff4217e05ffb
  - s08_97190723 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.251553744056622954478597190723 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | be04f484cb25c865a98d6966a8a4466b8d91c944c19a2559e37afece5e639cfd | 02dbe1084cf1d3213df01aba9819d8d39069a4b561124e6d562f2492d685ed4c
  - s09_49999399 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.119103007790104685328349999399 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 6acc426e53c1f20a4164323ed4d9c24788935eaca9fde8dbdc03a4a1fc0575ae | 62a7d5c4b225a94f91777691cf82c359f5986a6b3304ba1ed37dc43e7e32c81c
  - s10_64690948 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.100528875374392615883164690948 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 324b15cc214bbdd842a960978f1f5989422dbe1b831ba1723d14a263f9097b07 | d32659b50b81da78c1c225e5a0777c3a943f6155e6dd93f31944e00ef22320f2
  - s11_91451503 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.974231838993643875294591451503 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | c430e740ee58a458bddebd91517e9c9b26a5195da3714c0936bc48a9cdcc54e5 | e6e771bc54200a74aab3e4313159eacd3d1140cffe23c6bf6cff8ba6de55644d
  - s12_99326675 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.119112382580019512277199326675 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | b3c6dabcdef50f4aafb45dd9e1cc65ad57322c544343a93868f9c3c0c43d3763 | 849db214319432cfd24d238bf779fea9a32a90b4102058638419710bdd7cade0
  - s13_58644548 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.257309901904363136353558644548 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 63dad744965f7d7062d091c2158851d0cd9b5e6812d37f1a5ad4c760a0898865 | 80136a53887cba892ea1b37c737cf92aefa671fcc2b8b1527c76ff106e955bca
  - s14_82989023 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.710856184453574375681982989023 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 8798064f7b558a32cab2cce42a14109c5e56597f3860652098a7205e33a4ba34 | 16efb12e3e8f33131d154501a8f33bb0b2f29c2c3d3f722d1011fcf5d9684442
  - s15_03429956 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.157704419421776770850803429956 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | e5cccf92e2f6f8df69473ed9d945b8d8ec2ab92dc278115be7bcefcff4aadc0f | 3a3cb5922bcd583ef6049ec836ec2c75e2a234ad3031e1309ac590ab28b933c9
  - s16_35655702 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.290771672998343917733835655702 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 3358aeffd0439efe2a1c229683b209a7c592706a9ecd524922ac33db9573e566 | f40272ea4cfaf5d434877f1a9276653c694d0f86529a52349d2b14975baafe8d
  - s17_22208588 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.217003754665398185944222208588 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 4d20dab6e5c774ae2bf12fed6d324704fd6bdb6c10daa4b1b0749478601e65bb | 893e4f6f1ac45c7eff86a7320d1326d07e58bde3f6271c6849094f255c353f95
  - s18_28101912 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.338836086497476442422228101912 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | a2adb610aca4fb71d4635cd8ee837078661579d8e5fc04497fc95f9cae9efdc7 | 0e943574691883190851baffe8388e2d3bfee44ffbc57c52960e122867b9c8ff
  - s19_01728587 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.105668818471614727310401728587 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | a7e504a9c1b805ea72858d5ec3f5da4ce4861f188d06c6c6e6043fb6fc0f3481 | 58a68a3dc905bab358dce4d8fbce2073870b9aa8e248b36c71d0317ffc8c8fb5
  - s20_46296068 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.210325210330391088162246296068 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | a520a920e6ec3d6fcd19cfdba5bff08e3783820e4aba49f8b777babb71082acd | eb2a56d4e2f2396efd8fd70b5b56d0c113b4329bd86ae0c6c4c9a8d96539db0a
  - s21_94831579 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.215025279768597589654194831579 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 7cfae1bdf093fef9114f08975e895c01cb8c950300d278470056b8b66baed6f4 | ad4f385a8a51ef58771a4a8a1e4dffd93fc53fddfc336dfe719399381faaec76
  - s22_35096896 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.836069238386514194446535096896 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 65272d8425a17a0ef90f52f053a9c9f9cacc1961ef8a2e8ba4c29dc3fa9bad17 | acab26025157a28625ab50fc5247375d246b8b50dbb053ce417802a81aeb45e7
  - s23_30123261 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.330028672466554547975030123261 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | db5ec8e911e2fb41de0b1f1802600421340d5de19bfde74196d85928a8633bdb | 480d7eb7b223e5f884ee4a65525567b5d8107ae2acf16dd2ca3b3ac4f91e24c6
  - s24_54340221 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.935589030835619850813854340221 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 42505a0994a312601c592aa488ed329cd8368c9d2b1da08248bdc2ba8929c86a | 1c0a2ee3bf20573d709ddc1b18813fe055845393251885a8ef5d7b1af70c6c18
  - s25_67223105 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.242021689957163835677067223105 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | f20ac633d24e25face45d82f0f3a0bc697d7fafe19ce3da527b4bc31cef821eb | b270f8cbd410a34ac3a31c34e1cc94f9051136b3ab15bc9de5c0f27ad372f661
  - s26_71675188 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.142586890028838312099871675188 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 75edbd902b139879607e9557992b9591879ef7a8301def615a6b7d07d74e30e7 | ddfa669de5cf1614b1f95e68ad8b6017b8ee0bd2c48bcfa95303c1538a38fba0
  - s27_27937203 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.308173864007175205759127937203 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | ccc0a9debbf0ae9ace3cdedd0a103d518608a91ed332946c105a5c103ae25d12 | 64a80d21c05fc4bc05dc7eb2f5b83c77dae64f7c7b6a6f28625578fb2f1b2d2a
  - s28_31157221 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.166917895885112306210331157221 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | e5369ba0e3fc48ea934dbc8e87dc56fe206cea3fac9812b8ef337a0835424bd5 | 4a5eeb7dfad66ec6aa3a330f5796b6281524ec2593414ba630b5e3fc80b046eb
  - s29_01626646 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.222093617636215522160201626646 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | acdaeb54c1bda83cdbef34bb9cf5289b4d6a48f6a5707124d94e17078f269482 | 6dbf7925a631c453f9013f972c5c36e2f1b56ee74edc1f2d08772b4899b2bad4
  - s30_87948752 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.127453599361706523109887948752 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 3ca61cf18b6f618e910645e8d58d3c3e78552c056def25409b56ce2fa46e6b53 | 6538387e9e8e00c926fd93311a57cd6e806f08340de9c3a5ba0bda3af2f6e923
  - s31_68198743 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.528533812949351281779868198743 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 93c24dee321ab5c529b59955227124c40e40fb7ecc68e6362f919a0acc19769e | c4f673be7f351d5fd43fa02cf6fc19f30c521e32f0391a0ec5956f04fbb99c06
  - s32_12944967 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.246299838533098885113712944967 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | b81495e0630a52b5434e8267270c49e82a95f166c81bb628f1fc63de17931433 | 4a8a8051a108b295c91831dd0fcdbdf31120c2db575a37a235efa078942a5af9
  - s33_91363022 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.125720909151816023047691363022 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 089851facd3b8a7a7345b5c54892fd282cb4d1a1dc1b171097ad768ef265d3d1 | 15117d315846184641b411bac2e43c5f546ae13f4c33cc44e07ac81f9eea8cad
  - s34_61083116 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.181042260066107106641261083116 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 47b9cd1612ac854749aab043b6f8dd3b3055b83976604a19a8bb06208fcfb5e5 | a120c9932d4671fa453057bd4d3a8c189c81a42dc4273acaf430cda56329a1ab
  - s35_34512663 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.727603390945667532020334512663 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | f25cf2b25c0f9707eb33022ecfcfe38f9ad4d03e246aa11f8d0962ad524a7138 | e84b2042bdc241862f79e680a8c3e8ab19cd825ec844c8c1c41c713ecb66dc4b
  - s36_21030427 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.344641039466791920729021030427 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | dc4200426175d1dd118cb76b37da65189855d9a6659140d54b937975c247ea25 | ca35c3f42800d0a70b39a2563113a48d9b22c0c6e7be39898c615c7717f1c08f
  - s37_65086659 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.156109262950286158107265086659 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 9fe85d3f8293822215a662a9e51f482b652d953bfa8a360445009f814c424e67 | 2e991163c45fdc8168e5079c4a7300f10e8de6d2d02501d77a4e2df5284238ed
  - s38_63796424 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.178330932049310841596763796424 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | f9abcf9e25cc908eb57dadf8c5ea48ca9cb238f738b983392654cf92089ae1c1 | c2905a573b326e4779c21ab8c9df387ff0c7b8af2ba734680cffc820f351a69b
  - s39_86468291 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.162852187943393042497486468291 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | a5db5e0dd510aaa878d856523f401208bcfd4081f5efda3faeb76928cac232c4 | 2fdb11129b7c3980becaf7ea5006d1c9d6a5246f68e3951699ce7b5cf80f2c0e
  - s40_32934057 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.156484169252488757724732934057 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | dfcd7cc8b03796d35ecb09d553d961b939ba01b8f17127965161e78f4dd381ba | 1c144050e35d95e76f4764281ab4c2fe03672e5ad091519b065bdeddab3400ec
  - s41_59667918 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.329035627067454003459859667918 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 8b5408ac2a51c3c6d47776f0682848a58084b93befe8057def510fe38a23e7b9 | 555d7367ce9c03e7dc764d43fc354565d4c816799f3187a83bd82946c6ecb09e
  - s42_08766803 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.511709702680438236968808766803 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 44cf9cd952a9d56e1fdbef6e0098aa069f8ef90d3dc29304dce9924e93a58b20 | e68aa225b7e789124333adbcc229f2a81d9b24a93dcaad523c8a847e7efd29c6
  - s43_49284386 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.227090124167471881578249284386 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 5627c5e8cc26686092b03bebc9a59919caebeed90b1af56924b4e654b310a2ae | 7f279667539ebb53972fe201b4eeb9289bca2c2877d2f2ed200740a48dbab531
  - s44_77074054 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.137551777070555801928477074054 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 06757145158e082c78f1986cf6ef6fd48ad68b527a5d439aa7359656e659396e | 116379c927b9635f4b9e5cf35c5b77572291ea04445c4283f18c459e9f758046
  - s45_54978104 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.195981039603735773180554978104 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | b6e10787dc085fa76ef97bf8d40c4567f98465bdcc1f0f89ccc1d9faad165352 | 748f6f81bde9db57b1ad6c03f59d4da20b87493c43bbfd3d3eefdd40d4757c5f
  - s46_64259147 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.261901822058836577418164259147 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | e4057a0bfc0fe83c84131eca00dfa57473af5997c16c4b5e149f32de42c75156 | 9345cd2baf56e107e706c927ce45fede17dc7ccd5d9cab0ebacdb491db3cd040
  - s47_73791893 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.185768012616750858595573791893 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | fe5dd9be9cf13a62a0aad7d1c26927ca2f496ab8e425e70e2fff9d49d1c578d3 | 9d09429e57bf89a6acdafeea1c2bd4c846268e6bccb59eba43af4500c19784c1
  - s48_07655419 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.333137226007728628082507655419 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | a0fe7f1198215f24e7bd22f55303fcc0ec7f09a37d6e3035fec35e94590c8f61 | ab48c286c77e09f1ac3a87253d6bd2d2fc06ed05b1d739c4344fa4bf6cc932ff
  - s49_45463794 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.140420642127541485958645463794 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | e69726db2a699bc94deaf5f07b355b1d02e9daf9652c8ced476dcf65ce39937d | 0e5118baffa1d97f2732674e086f515ed55f14a66b120a52f9c3e0bb2c2bd691
  - s50_31123456 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.222973359171998069805331123456 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 2eedca316bc36c4a86d9af5c64a9968008821442163833da477a1a80fb620219 | d35102e41a8df9fa38e597ffb0db61e9146dc8403a64cf4c423b9ec9674424bd
  - s51_04704817 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.231965631881885468731704704817 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | bddabba30f38d263b42b93a98df671307b042d37c7eaf4e8263b028e6509bc37 | 7198a47d4c8064fd7cd17ff58afe7e77f8c5f775774fcb705002b9da23cd789c
  - s52_50757955 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.211523835321474067624750757955 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | a6b132be6a7ad5cc76c032cde5994b491c9e38ea2ede92702696ca9b88a1720a | d7224784cd68804a03d48a4d323091d0db20a42407046d9947db65b00f8b8306
  - s53_38766543 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.915987102967835175513138766543 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 11b9099ada2124d39ccd0436a1468f9ef839f04891b5013726ba9eca9dee4273 | fc47e2f80275d7288b4c69ed9e405b910fd0c2ff755fa5cff1095a303266ea81
  - s54_28023662 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.180515837051686418243128023662 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 69f092fb7d73bba2465b0d41b98d3b34e6c60376814e86e5ec9d0b5f34c49f1d | efca6d51bca94de16716d699c37ac8abdef6b5f63418648102b7d4a20ef5a703
  - s55_09571329 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.111298492802728795991509571329 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 6b5029667c7fa38158211cee82a0751dc138505ac85ca23f54664e36df840d4d | f0715cc16f84bcd652cea57b59b022c0022081b2176f1f8a01d5844dc3f600d7
  - s56_60523087 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.500053882876988814434760523087 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 2bae0770657bfa6389a9815f1a002cc4a6144ffa6aa68dc24161337fce619c75 | f5759c915c296e870095175637abf2109b6bf09772b2108fed382c3e76f86bff
  - s57_73596720 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.146832029255514583257873596720 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 34fee9614bc971030b962990bd6ca78bdbc0cd95a2f28fdc0d7ff39c7bc7725f | f0bca9bf2d68f5cc0fe51d5e34f643999d12775cb1474377ac409d3b3434cdca
  - s58_63512187 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.218366515460566625513863512187 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 88a7fa1624ff3040b97a3484b56766580aefcf1e4bfacb11bccf39c470d89ba4 | a54c6854132d011c633b1b95bd2b7c47306114bebc7f4cdc41eeb30b51c5b758
  - s59_71310047 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.330608579975431011295271310047 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 6dc42fd05ef8e548694749978ab22788f4b06f7c713091d647e0b50f22fae79a | 6f9ef43fc7a0b5a2b5e81be574d55c24bd08d58b47639dd30ed65d4ffc44d5ee
  - s60_69698211 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.335467263762727878971669698211 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 171ac6e63236bcbce68ac582028e474ed4babd648a575d6be23bbc013f49ce27 | 16745585e0decf8063090fe9c21a5c6a5f0f232e65d42df17f91c8a53b485c2d
  - s61_71213999 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.291556487015660661141171213999 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 6d3cdce39d214740fae067f40940fdce7ba78d6c8f21d46be200220a725699a1 | 2de89dc48905c37aa7c3e26cb98e12c23ef09f644c15cfea081600acf2dcb5a5
  - s62_13893284 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.661722880697400006631413893284 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 0a1a2f97a4629c4b57b1ac7a35d450d0cb99d53c995f04772cc5d8e7ef7dda75 | d1be3d719bfa2273e850eaa25cce89fc75367c3a112999e8913553b6bf6e4a53
  - s63_95815137 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.182850796039719973103095815137 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | 4482f76df2181c37bf9fb610de372f81d21052b10d1b2a00444b57802cfa88bd | d44cb24db70d5845d6c99a8f9000317bec08e6a21b79cc06c56b1ec5ca65793c
  - s64_72505887 | 1.3.6.1.4.1.14519.5.2.1.7311.5101.755174112502319683076072505887 | tfl_dyn_fast_tra_1.5x1.5_t3.5sec | 16 | d5a80f195c437e4f3731ee9c426b94b92467fc4a94cae1c055b0760857c9c311 | 8f7fb086019e91d0310d519c03768ca63b6af3bed8ac1d351796a6b75af51776

### mr_abd_dixon_01 -- Abdomen MRI with 4-point Dixon (water/fat/in/opp) + T2 axial and coronal

- Modality / region: MR / Abdomen; contrast: Dixon series pre-contrast
- Scanner: SIEMENS Skyra
- Content: 6 series, 437 files; size on disk 86.2 MB
- SOP classes: MR Image (1.2.840.10008.5.1.4.1.1.4) x437
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection CPTAC-PDA
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/k9/tcia.2018.sc20fo18
- Required citation: National Cancer Institute Clinical Proteomic Tumor Analysis Consortium (CPTAC). (2018). The Clinical Proteomic Tumor Analysis Consortium Pancreatic Ductal Adenocarcinoma Collection (CPTAC-PDA) (Version 15) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/k9/tcia.2018.sc20fo18
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: C3N-00302; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.3320.3273.253612125559406659861387502732 (study date is de-identification shifted: 1999-10-19)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=CPTAC-PDA
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_23083780 | 1.3.6.1.4.1.14519.5.2.1.3320.3273.300656874691038533233923083780 | t2_haste_cor_p3_mbh | 40 | 3d7b58973af364711af6f703f09b7e09e16f341815df67001c9b210b4a0445c6 | da7d9b783c9f83010e0999b4fb2752e3835979124c02e557629f2aab04ac7891
  - s02_07704455 | 1.3.6.1.4.1.14519.5.2.1.3320.3273.260445215974464829000307704455 | t1_vibe_dixon_tra_p4_bh_320_opp | 88 | ae7532e7e5ed3a779f46ca1d4d071c272dc99517c28ad89f6bb9f4e42463ec29 | 17cab1b5e76955ada9f88155372b7f3bb9cf6467d8e058eb17ebb82b3f029380
  - s03_71474985 | 1.3.6.1.4.1.14519.5.2.1.3320.3273.193248938199183056858771474985 | t1_vibe_dixon_tra_p4_bh_320_in | 88 | 094cbc0518e2cf6dab50a72950485eb85ff4791ac31b500ef8bfcbbbc9d5e5c4 | 44cd6750f2f97f2c213144a6001a1d4493358cf7cb40998d13a5f1574a774b1a
  - s04_78147754 | 1.3.6.1.4.1.14519.5.2.1.3320.3273.207097360184134390845378147754 | t1_vibe_dixon_tra_p4_bh_320_F | 88 | a48cce274c317ab05dfdec333eb78f5ee1e72bbb3325c54aa00d36446c3b9103 | f63bf9b66b0ad34b55ebad0112488e513777f0d0d15ad5aeb25b6f928146da35
  - s05_42949403 | 1.3.6.1.4.1.14519.5.2.1.3320.3273.184190094205976004751942949403 | t1_vibe_dixon_tra_p4_bh_320_W | 88 | 2ca6fbaedeefa32b5c2679bcae3598ee880c29de4bd9813bb883b6ac1d31d0cb | 041ce7c078148e3bb5708ca56e41cc2aa9edb54998a83300bf1fd4f59173f740
  - s06_72396497 | 1.3.6.1.4.1.14519.5.2.1.3320.3273.146856507904061684897672396497 | t2_tse_fs_tra_p2_mbh_320 | 45 | 7ab1de5c3ff920af2813250115c0712a10c813f2686815ea05e293e1d90f1749 | c5e6dacb0bf673183c484333d233f203ef9192a191eb4aef555a3d4096eacb00

### mr_cspine_01 -- Cervical spine MRI (sag T1/T2/STIR, axial T1/T2, post-contrast)

- Modality / region: MR / Cervical spine; contrast: pre and post gadolinium
- Scanner: SIEMENS Aera
- Content: 9 series, 221 files; size on disk 88.6 MB
- SOP classes: MR Image (1.2.840.10008.5.1.4.1.1.4) x221
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection CMB-MML
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/szkb-sw39
- Required citation: Cancer Moonshot Biobank. (2022). Cancer Moonshot Biobank - Multiple Myeloma Collection (CMB-MML) (Version 11) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/szkb-sw39
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: MSB-04950; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.1.30494699489348966005170540216250942766 (study date is de-identification shifted: 1960-07-21)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=CMB-MML
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_54249966 | 1.3.6.1.4.1.14519.5.2.1.1.15647983913246979944822407697254249966 | localizer | 10 | 85c9852cee27e0f780761c4e195eabd7d1b63b13967a95b60f28b42a9f3fd68c | 1bd9a59f902932577acbf910155dd856bb833b4d68b939cba5c6948b8cb6a024
  - s02_67120866 | 1.3.6.1.4.1.14519.5.2.1.1.18889606248679952455486221747767120866 | T1 SAG COUNTING | 17 | 920bb72327169e3a0978ade6f9ecba5264b27b97cc15db2508a69682d0ce4a78 | 22d1357256c2d26db1b4f9320e8e08cd7fa7684dc3478e0e66209ea5848f8f7e
  - s03_99862753 | 1.3.6.1.4.1.14519.5.2.1.1.15960810062733321186480492156799862753 | T2 SAG | 18 | a63baee2a036567924cecdcf49cf1fee00a750c85d7a5053e4eacc0375ec11b3 | 3f115227850fe2b5f6be65586248376e3a0d4ce562f7994b424dfc9bf719da44
  - s04_25994088 | 1.3.6.1.4.1.14519.5.2.1.1.9913867491765754930905037156125994088 | T1 SAG | 18 | 353fade6af8c3c885c62af5c59aaf6a31d11a24284b4f4e9de134ed0e308544a | d1d7de73c668c26accdddb9a084ec20b7b37eee44d04e98ba8cd763819001150
  - s05_42484439 | 1.3.6.1.4.1.14519.5.2.1.1.67965223608873914236955082514742484439 | STIR SAG | 18 | 2514530054719683007781f67cb22b792d6588a26f6dd7c93a487255d6a271c9 | 0be57221b356fe7816cc0c604efd1f52d172ad300e40fad2efd6e2a6950f977b
  - s06_57229783 | 1.3.6.1.4.1.14519.5.2.1.1.18664334524423652067212780898757229783 | Ax T2 | 40 | 7bd3c752129388767e5d822bad359832d53f5311c1dd6e048be9f62dcd9cb348 | 0cdf53ef6046d7c275205ef56515a4743c82722c3026d9436a570ac1040d7087
  - s07_41864856 | 1.3.6.1.4.1.14519.5.2.1.1.30413071533099752822905716080441864856 | Ax T1 | 40 | a562ea80821a8660185b94a3018a11ea236221f17c1645676ff685278cfd94e3 | 6bd15a4c3eae8a990b42740b5dbe09ef0149633d7f3de4739ee329f44b58a723
  - s08_36300286 | 1.3.6.1.4.1.14519.5.2.1.1.72396652135452738632160390366836300286 | T1 SAG FS POST | 15 | b6f8ecc436e9398ca025658171e7a455b23bf2fd63351157a778d098bb018b2a | 76799c9221ce09c4e7502854c6d38f8ed5944a168f50464c6a70b98638d89472
  - s09_15378508 | 1.3.6.1.4.1.14519.5.2.1.1.27255218835223924342589952135815378508 | T1 AX FS POST | 45 | 4ade914487d7511d3091c2e0eed373a6a59469c71a570654fd8bfb8dd68408bd | 46029876a7b82ea995025386255d7cc05c829549959dd05b54748e18916ab3fa

### mr_tspine_01 -- Thoracic spine MRI (sag T1/T2/STIR, axial T2, post-contrast)

- Modality / region: MR / Thoracic spine; contrast: pre and post gadolinium
- Scanner: Philips Ingenia Ambition X
- Content: 9 series, 305 files; size on disk 107.6 MB
- SOP classes: MR Image (1.2.840.10008.5.1.4.1.1.4) x305
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection CMB-MML
- License: Creative Commons Attribution 4.0 International (CC BY 4.0) <https://creativecommons.org/licenses/by/4.0/>
- Collection DOI: https://doi.org/10.7937/szkb-sw39
- Required citation: Cancer Moonshot Biobank. (2022). Cancer Moonshot Biobank - Multiple Myeloma Collection (CMB-MML) (Version 11) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/szkb-sw39
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: MSB-03406; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.85886217708805631716987515459175061482 (study date is de-identification shifted: 1959-10-01)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=CMB-MML
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_47536488 | 1.3.6.1.4.1.14519.5.2.1.195073298965001991377207569526147536488 | SURVEY_SAG | 10 | e1dfaf3a4e0733297cafed10b166244eeb7674977d31b28ef670517b89ff0470 | 5283b0f530a805e5409ef11637ba62829ac5f76aca0fa4073411b8835dca4693
  - s02_33572065 | 1.3.6.1.4.1.14519.5.2.1.64106899791122281503409848597533572065 | SURVEY | 9 | 028a45a8b2bbc0beb376c358b1f5de79178426f3d8a8878ba3126d71b4ba2205 | 8990dd9cd7f5bdf74e21d0864f9c6fefb58cae1740c9e427de3115b3953686ae
  - s03_13887173 | 1.3.6.1.4.1.14519.5.2.1.141345030630460597109930890698913887173 | Tsp Sag T1 | 18 | 9b5232986ac2e83205937634f5313d02df6a8168477244343da71cb4d3e87922 | 2b9405bf361d02ab1a9ffc3d5234266eee4297ddddf2dae20f9e3c13a6a67b97
  - s04_67732669 | 1.3.6.1.4.1.14519.5.2.1.10045637252003332411478233689267732669 | Tsp Sag STIR | 18 | d9d2c1c11839c4774cd3e8b678f5c3c471b31762852ca53940908e7e7772b938 | 4380ee26bb8fba0a849d40c9c972787310546eddc120abf821ea69f4d6096ccf
  - s05_21047468 | 1.3.6.1.4.1.14519.5.2.1.103356099180840875947416273836621047468 | Tsp Sag T2 | 18 | cb732cf7a202b9d4ab799c1b29268f840f6d71156fc577f1569f4b568c0a8e13 | 3c7757af8fb4288ce70e35253e623395f792ef0b61809890566d48bb047792b5
  - s06_58164362 | 1.3.6.1.4.1.14519.5.2.1.92336060649371093849912591784058164362 | Tsp Ax T2 entire Tspine | 46 | ba0f1029e336af0e20438d2aeddd46c0274500e7d14dff0bf44ee908ebf299d6 | 9f176e884de0e42335e3aa6295394ec321cf908a6627457ed0b8416dad1631ee
  - s07_99604681 | 1.3.6.1.4.1.14519.5.2.1.149766579865298509946571047021599604681 | Pre T1W_TSE_160mm | 84 | ffc545013cd1a1f43e0ec296b5a803a57c39343cd6434d5db390112bf512eea5 | 969b3aa4b9d0dc3a33bb143c800b1484cec4c8eaddf28b48961e43021a9f408e
  - s08_51607193 | 1.3.6.1.4.1.14519.5.2.1.46634209371978502521696679251607193 | Post Tsp Sag T1 | 18 | b7a641dc4aa3c216bbfb611a4102ac1739dddf3932d7b25da21ed874a458624b | a0e284cc85d2005fce4c43dfb96fecf947d07ad4d6ab8b90b0e62966232d9342
  - s09_56063034 | 1.3.6.1.4.1.14519.5.2.1.162625578273719060358708178858056063034 | Post T1W_TSE_160mm | 84 | ec070277c4d2ac70dead61561289a77c1409da464fa088d98929e4cd98057699 | e6aeac865ce95395d0460970cd24e9c74dcbfc4a03c9ed37d4879879242ca219

### mr_breast_01 -- Bilateral breast MRI (T1, T2, IR, DCE pre + early post)

- Modality / region: MR / Breast; contrast: DCE (gadolinium)
- Scanner: SIEMENS Avanto
- Content: 5 series, 492 files; size on disk 143.1 MB
- SOP classes: MR Image (1.2.840.10008.5.1.4.1.1.4) x492
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: TCIA collection TCGA-BRCA
- License: Creative Commons Attribution 3.0 Unported (CC BY 3.0) <https://creativecommons.org/licenses/by/3.0/>
- Collection DOI: https://doi.org/10.7937/K9/TCIA.2016.AB2NAZRP
- Required citation: Lingle, W., Erickson, B. J., Zuley, M. L., Jarosz, R., Bonaccio, E., Filippini, J., Net, J. M., Levi, L., Morris, E. A., Figler, G. G., Elnajjar, P., Kirk, S., Lee, Y., Giger, M., & Gruszauskas, N. (2016). The Cancer Genome Atlas Breast Invasive Carcinoma Collection (TCGA-BRCA) (Version 3) [Dataset]. The Cancer Imaging Archive. https://doi.org/10.7937/K9/TCIA.2016.AB2NAZRP
- Also cite (TCIA): Clark K, Vendt B, Smith K, Freymann J, Kirby J, Koppel P, Moore S, Phillips S, Maffitt D, Pringle M, Tarbox L, Prior F. The Cancer Imaging Archive (TCIA): Maintaining and Operating a Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013. DOI: 10.1007/s10278-013-9622-7
- Patient ID: TCGA-EW-A1IY; StudyInstanceUID: 1.3.6.1.4.1.14519.5.2.1.1869.4002.323075922339421294281826547912 (study date is de-identification shifted: 2001-06-20)
- API query per series: https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID=<uid> (no login; returns zip); series metadata: .../getSeries?Collection=TCGA-BRCA
- Downloaded: 2026-12-10
- Series (uid | description | files | content sha256 = sha256 of sorted per-file sha256 list | zip sha256 at download):
  - s01_46227579 | 1.3.6.1.4.1.14519.5.2.1.1869.4002.209741730939031619108046227579 | T1 se ax bilat | 36 | 06518ccabba182261c2b2d98a3bdea2bfbeaf14b8820759b9b1ef4618ce18552 | 075a960f9fdea53ddcae43371bf293c3a5f2a808268c0a156ad7f32f68c0214b
  - s02_25972851 | 1.3.6.1.4.1.14519.5.2.1.1869.4002.505294946139745851309925972851 | T2 fse ax bilat | 36 | ca10e4bb427ce81d1b7ffe3888d29ba2f5e81ff7767af8c2bfcf95a0dddfdda5 | d39dd8800bb907812d61d895516fe0ebbbd9dbdaa18fcce7ed998657299bcad6
  - s03_33962086 | 1.3.6.1.4.1.14519.5.2.1.1869.4002.338448036470694875333933962086 | Ir fse ax bilat | 36 | 157caa90c1be2f158e7c2c133884dff27fc9ac8a437bb4c25dd1f1e69d28b367 | f5b9b64b5a1222adadb93181d5085238ec54854887de8d3eb28e98ffb3b168d0
  - s04_20535798 | 1.3.6.1.4.1.14519.5.2.1.1869.4002.283381075632231311267120535798 | AX_dynVIEWS pre | 192 | 702cb9f866bed12493f1d29d5f164a932a16b9143f8a903e2a2c279e1cb5febb | 17c16e44be781a1e80cbcf0f8a4e0953a23eb1afcd6433270bbf9e11a51109a5
  - s05_77438319 | 1.3.6.1.4.1.14519.5.2.1.1869.4002.287879241931602037509977438319 | AX_dynVIEWS 1min gad | 192 | fc1fb422958c1fe336d48a93c32a4803d025e3e25b6f1ac7253758913b2b83a0 | 9747c4d0a4ded1beda2835f4cf4f219b7c53ce58ae058faa45d62669c9e004e4

### enh_ct_01 -- Enhanced CT multi-frame (SOP 1.2.840.10008.5.1.4.1.1.2.1)

- Modality / region: CT / n/a (test); contrast: n/a
- Scanner: various test files
- Content: 1 files; size on disk 1.1 MB
- SOP classes: Enhanced CT (1.2.840.10008.5.1.4.1.1.2.1) x1
- Transfer syntax(es): Explicit VR LE (1.2.840.10008.1.2.1)
- Source: GitHub pydicom/pydicom-data @ abc42b90985fb6cf385aa4af766d2c9c94a257a4
- License: MIT License (repository license; individual files carry upstream permissive terms, see repo) <https://github.com/pydicom/pydicom-data/blob/abc42b90985fb6cf385aa4af766d2c9c94a257a4/LICENSE>
- Collection DOI: n/a
- Required citation: pydicom contributors. pydicom-data test data, https://github.com/pydicom/pydicom-data (commit abc42b90985fb6cf385aa4af766d2c9c94a257a4). MIT license.
- Downloaded: 2026-12-10
- Files (name | sha256 | URL):
  - eCT_Supplemental.dcm | 0a4c3aa02d1b0b4826daa5ffe85ef13be83c1433842a9a98b901e075136dd86f | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/eCT_Supplemental.dcm

### enh_mr_01 -- Enhanced MR multi-frame (SOP 1.2.840.10008.5.1.4.1.1.4.1), several transfer syntaxes

- Modality / region: MR / n/a (test); contrast: n/a
- Scanner: various test files
- Content: 5 files; size on disk 0.3 MB
- SOP classes: Enhanced MR (1.2.840.10008.5.1.4.1.1.4.1) x4
- Transfer syntax(es): Explicit VR LE, JPEG 2000 Lossless, JPEG-LS Lossless, RLE Lossless (1.2.840.10008.1.2.1, 1.2.840.10008.1.2.4.80, 1.2.840.10008.1.2.4.90, 1.2.840.10008.1.2.5)
- Source: GitHub pydicom/pydicom-data @ abc42b90985fb6cf385aa4af766d2c9c94a257a4
- License: MIT License (repository license; individual files carry upstream permissive terms, see repo) <https://github.com/pydicom/pydicom-data/blob/abc42b90985fb6cf385aa4af766d2c9c94a257a4/LICENSE>
- Collection DOI: n/a
- Required citation: pydicom contributors. pydicom-data test data, https://github.com/pydicom/pydicom-data (commit abc42b90985fb6cf385aa4af766d2c9c94a257a4). MIT license.
- Downloaded: 2026-12-10
- Files (name | sha256 | URL):
  - emri_small.dcm | 151233ec63f64ebb63b979df51aa827cd612a53422c073f6ef341770c7bc9a56 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/emri_small.dcm
  - emri_small_big_endian.dcm | 8e18ed3542bc4df70dc6acda87eab5095b19e2b4c1b7fb72ba457e7c217b1ab7 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/emri_small_big_endian.dcm
  - emri_small_jpeg_2k_lossless.dcm | b2b4063359a08ed3b0afa9f4e4f72f84af79e5116515b446d9a30da9dc7f1888 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/emri_small_jpeg_2k_lossless.dcm
  - emri_small_jpeg_ls_lossless.dcm | 24de03c9c0f8b5aa75d7fbcc894f94e612b66702175b4936589a0849ec9f87b4 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/emri_small_jpeg_ls_lossless.dcm
  - emri_small_RLE.dcm | 93c19bca3fb6b7202dcd067de8d16cb6b3f7c6e9a0632e474aab81175ee45266 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/emri_small_RLE.dcm
- Note: emri_small_big_endian.dcm is Explicit VR Big Endian (retired syntax) -- extra robustness test.

### codec_pydicom_data_01 -- Compressed transfer syntax samples from pydicom-data (CT/MR/US): J2K lossless/lossy, JPEG lossless, JPEG baseline, RLE, JPEG-LS

- Modality / region: CT/MR/US / n/a (test); contrast: n/a
- Scanner: various test files
- Content: 10 files; size on disk 9.7 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x2; US Multi-frame (1.2.840.10008.5.1.4.1.1.3.1) x1; MR Image (1.2.840.10008.5.1.4.1.1.4) x3; Segmentation (1.2.840.10008.5.1.4.1.1.66.4) x1; Secondary Capture (1.2.840.10008.5.1.4.1.1.7) x3
- Transfer syntax(es): Explicit VR LE, JPEG 2000, JPEG 2000 Lossless, JPEG Baseline, JPEG Lossless SV1, JPEG-LS Lossless, RLE Lossless (1.2.840.10008.1.2.1, 1.2.840.10008.1.2.4.50, 1.2.840.10008.1.2.4.70, 1.2.840.10008.1.2.4.80, 1.2.840.10008.1.2.4.90, 1.2.840.10008.1.2.4.91, 1.2.840.10008.1.2.5)
- Source: GitHub pydicom/pydicom-data @ abc42b90985fb6cf385aa4af766d2c9c94a257a4
- License: MIT License (repository license; individual files carry upstream permissive terms, see repo) <https://github.com/pydicom/pydicom-data/blob/abc42b90985fb6cf385aa4af766d2c9c94a257a4/LICENSE>
- Collection DOI: n/a
- Required citation: pydicom contributors. pydicom-data test data, https://github.com/pydicom/pydicom-data (commit abc42b90985fb6cf385aa4af766d2c9c94a257a4). MIT license.
- Downloaded: 2026-12-10
- Files (name | sha256 | URL):
  - 693_UNCR.dcm | cc4cdd599231922ecf63de2ddacf03d51c4588805c9154c2eef1ff49c23b32be | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/693_UNCR.dcm
  - 693_J2KR.dcm | c392d8bd1f952ed2d9387d5143d34c5a29ac9d74566688169731a50ac6a82aa2 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/693_J2KR.dcm
  - MR2_UNCR.dcm | c14c7f0c6e25bd4dfbb822fe264e540fc7142bf1c9d15d4c652ec8f5f97fa9e8 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/MR2_UNCR.dcm
  - MR2_J2KR.dcm | 707f0a1b648b79f17b61e241af31fb9edea7fe596681a4bcab6cce890300a9a5 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/MR2_J2KR.dcm
  - MR2_J2KI.dcm | 8319846e6ad6dc70dbbaf61748b1987a6807fd02db3da24e7989fd5a5ce19e4e | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/MR2_J2KI.dcm
  - JPEG-LL.dcm | c9d000c75d92b143ce1c0421471a7e9a69c8996d98b2589e533e311615a10079 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/JPEG-LL.dcm
  - color3d_jpeg_baseline.dcm | c8798b8abf8ae0a18e8c9952e7c7f75f3cc8465234b1b63f9e3ba3bebb9d5625 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/color3d_jpeg_baseline.dcm
  - JLSL_16_15_1_1F.dcm | 61f38f250a7dc82c44529c0face2eeab3ffd02ca8b9dfc756dd818eb252104b6 | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/JLSL_16_15_1_1F.dcm
  - JLSL_08_07_0_1F.dcm | 308fb028c8fbdd1e9a93e731978ea4da6b15cb55b40451cf6f21e7c9ba35dd8a | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/JLSL_08_07_0_1F.dcm
  - liver_rle.dcm | 33c04d95bdbfd05c56812f9d0a8705ad038acbe1a61c740f3cac2b6af2de4fbb | https://raw.githubusercontent.com/pydicom/pydicom-data/abc42b90985fb6cf385aa4af766d2c9c94a257a4/data_store/data/liver_rle.dcm
- Note: 693_*: CT, MR2_*: MR; UNCR = uncompressed reference for J2K comparison. Others are non-CT/MR (US multiframe JPEG baseline, NM/other JPEG-LS, liver = RT/other) used purely as codec tests.

### codec_pydicom_01 -- Compressed transfer syntax samples from pydicom repo: CT J2K lossy, MR RLE/JPEG-LS/J2K lossless, JPEG baseline/extended RGB

- Modality / region: CT/MR/other / n/a (test); contrast: n/a
- Scanner: various test files
- Content: 9 files; size on disk 0.1 MB
- SOP classes: CT Image (1.2.840.10008.5.1.4.1.1.2) x2; MR Image (1.2.840.10008.5.1.4.1.1.4) x4; Secondary Capture (1.2.840.10008.5.1.4.1.1.7) x3
- Transfer syntax(es): Explicit VR LE, JPEG 2000, JPEG 2000 Lossless, JPEG Baseline, JPEG Extended, JPEG-LS Lossless, RLE Lossless (1.2.840.10008.1.2.1, 1.2.840.10008.1.2.4.50, 1.2.840.10008.1.2.4.51, 1.2.840.10008.1.2.4.80, 1.2.840.10008.1.2.4.90, 1.2.840.10008.1.2.4.91, 1.2.840.10008.1.2.5)
- Source: GitHub pydicom/pydicom @ 1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46
- License: MIT License (repository license; individual files carry upstream permissive terms, see repo) <https://github.com/pydicom/pydicom/blob/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/LICENSE>
- Collection DOI: n/a
- Required citation: pydicom contributors. pydicom test data, https://github.com/pydicom/pydicom (commit 1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46). MIT license.
- Downloaded: 2026-12-10
- Files (name | sha256 | URL):
  - 693_J2KI.dcm | 8d5d503fd46b9a59c628762d71d7391ea1a2a5fd8d339ac82ef9e281a15ef65f | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/693_J2KI.dcm
  - CT_small.dcm | 3dd31e5cc835b3f2cdd46c9da1982f59251e78518fefa8163d914631c66437d6 | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/CT_small.dcm
  - MR_small.dcm | 3f27d1c22f1a66e80d7bb7c911e8610fd0bb70325a76746a7adb1c0ddefcf2bb | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/MR_small.dcm
  - MR_small_RLE.dcm | 2e5cb60878dc0acc494298ccdad28fce2cf14c51096e5d8cedab40248ea02e6c | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/MR_small_RLE.dcm
  - MR_small_jpeg_ls_lossless.dcm | b2b69dd2ae854bf7dfada6745709cd5d8a4573ea12387adbbdc56e8be6056206 | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/MR_small_jpeg_ls_lossless.dcm
  - MR_small_jp2klossless.dcm | 4c0049e0355b560c8c846538d827afbdae5311b20fc5e5a93a3892e109bb140d | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/MR_small_jp2klossless.dcm
  - SC_rgb_jpeg.dcm | 868ec7a87827844f66be5fd25c01dc76d3a87dd72b69e06c4651c28aac9ade5f | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/SC_rgb_jpeg.dcm
  - JPGExtended.dcm | 13d217617fcadc22c069ec7b18e94731d346c5d83703bc152f692877cab5085f | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/JPGExtended.dcm
  - JPEG2000.dcm | 5be539024e6803029a7b73c0f8e72e88d032e3a0bc05922c0c047344780aa8e1 | https://raw.githubusercontent.com/pydicom/pydicom/1c3368e7adfa9f39b72ef17dd0fa2f035f0cfe46/src/pydicom/data/test_files/JPEG2000.dcm

## Coverage map (targets 1-15)

1 head CT: ct_head_01 | 2 chest CT lung: ct_chest_01 | 3 abd/pelvis IV contrast: ct_abdpelvis_contrast_01 |
4 extremity CT: ct_foot_01 | 5 metal implant CT: ct_hip_implant_01 | 6 whole body CT: ct_wholebody_01 |
7 enhanced CT: enh_ct_01 | 8 codecs: enh_mr_01, codec_pydicom_data_01, codec_pydicom_01 | 9 C-spine CT: ct_cspine_01 |
10 brain MR: mr_brain_01 | 11 joint MR: mr_knee_01 (small), mr_shoulder_01 | 12 abd/pelvis MR: mr_prostate_01, mr_abd_dixon_01 |
13 C/T-spine MR: mr_cspine_01, mr_tspine_01 | 14 enhanced MR: enh_mr_01 | 15 breast MR: mr_breast_01

## Gaps

- Thoracic spine CT: not downloaded. TCIA CMB-MML has one TSPINE-labelled CT series that is a 1-image scout; no clearly
  thoracic-spine CT study was identified in the time spent. (ct_cspine_01 covers the cervical spine; ct_chest_01 and
  ct_wholebody_01 include thoracic vertebrae.)
- Multi-planar clinical knee MRI (sag PD FS / cor / ax): no openly licensed DICOM found. Zenodo is not reachable from this
  environment (HTTP 403 for scripted access); figshare/OSF searches found no DICOM knee MRI; fastMRI and SKM-TEA need
  agreements; KMAR-50K and Rijeka knee sets are NC/ND licensed or not DICOM. mr_knee_01 (TCIA Soft-tissue-Sarcoma STS_051,
  axial T1 + axial FSE T2 FatSat only, 96 images) is a small substitute; mr_shoulder_01 gives a full multi-planar joint exam.
- Enhanced CT/MR: only tiny synthetic-ish pydicom-data test objects exist (eCT_Supplemental, emri_small); no large
  clinical enhanced multi-frame CT/MR was found: the TCIA series metadata lists no single-instance large CT/MR multi-frame
  objects (all series are classic one-slice-per-file). All were checked via series image count vs size.
- JPEG baseline (1.2.840.10008.1.2.4.50) CT/MR: only non-CT/MR samples (US colour multi-frame `color3d_jpeg_baseline.dcm`,
  SC RGB `SC_rgb_jpeg.dcm`) were found; JPEG Extended (.51) is an 8-bit NM/SC file. JPEG 2000, JPEG-LS, RLE and JPEG
  Lossless have CT and/or MR samples (693_*, MR2_*, MR_small*, emri_small*).
- Lossy JPEG baseline/J2K are from pydicom test files whose upstream origin is mixed (GDCM, dcmtk, NEMA-style samples);
  they are redistributed by pydicom under the MIT license; treat as test fixtures only.
- Collections not in the public list (as of 2026-12-10) and therefore unavailable without login: TCGA-GBM, CPTAC-GBM,
  RIDER Neuro MRI, Head-Neck-PET-CT, CQ500 (not on TCIA), CT-ORG. UPENN-GBM's public DICOM holds only DSC/DTI series
  (structural T1/T2/FLAIR are NIfTI), so it was not used. mr_brain_01 is from ACRIN-NSCLC-FDG-PET (brain-metastasis staging MRI).
- No NIfTI extras were added (not needed).
- Notes on representativeness: ct_abdpelvis_contrast_01 (Pancreas-CT) has no body-part/contrast tag in its header; the
  Pancreas-CT paper documents portal-venous IV contrast. ct_chest_01 (LIDC-IDRI) contrast status is not recorded.
  ct_cspine_01 and ct_head_01 contrast status is from the study description / not recorded.
