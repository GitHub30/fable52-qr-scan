## 読み方と注意点

- **極小・ボケ・手ぶれ**:1.0 px/モジュールは fqr {{S('1.0','fqr','module size')}}%・neonqr {{S('1.0','neonqr','module size')}}% で同位、他は {{S('1.0','wechat','module size')}}% 以下。
  ガウスボケ σ=2.0 px(モジュール幅の 0.67 倍)は fqr {{S('2.0','fqr','Gaussian')}}% 対 neonqr {{S('2.0','neonqr','Gaussian')}}%、σ=2.4 px は {{S('2.4','fqr')}}% 対 {{S('2.4','neonqr')}}%。
  円形のピンぼけは半径 3 px で fqr {{S('3.0','fqr','defocus')}}%・neonqr {{S('3.0','neonqr','defocus')}}%、**半径 4 px では全デコーダ 0%** です。
  手ぶれ 12 px(2.7 モジュール)は fqr {{S('12.0','fqr')}}% 対 neonqr {{S('12.0','neonqr')}}%。
- **照明**:約 20 階調(コントラスト 0.08)は fqr {{S('0.08','fqr')}}%・neonqr {{S('0.08','neonqr')}}%。約 40 階調にくっきりした影が重なると
  fqr {{S('40 grey levels + shadow 0.5','fqr')}}% に対し、次点は WeChat {{S('40 grey levels + shadow 0.5','wechat')}}%、neonqr {{S('40 grey levels + shadow 0.5','neonqr')}}% です。
- **複合劣化**:「2.8 px/モジュール+ボケ+影+ノイズ 25+射影」は fqr でも {{S('2.8 px/module, blur 1.5, shadow, noise 25, perspective 0.15','fqr')}}% で、実用にはなりません(他は 0%)。
- **実写**:fqr {{RT('fqr')}} / {{Rn()}}({{pct(100*RT('fqr')/Rn())}})、qrscan {{RT('qrscan')}}、zxing-cpp {{RT('zxing')}}、OpenCV(Aruco 版){{RT('opencv')}}、neonqr {{RT('neonqr')}}、WeChat {{RT('wechat')}}、ZBar {{RT('zbar')}}。
  fqr が下回るのは `glare`({{RT('fqr','glare')}} 対 qrscan {{RT('qrscan','glare')}})、`pathological`({{RT('fqr','pathological')}} 対 neonqr {{RT('neonqr','pathological')}})、`high_version`({{RT('fqr','high_version')}} 対 zxing-cpp {{RT('zxing','high_version')}})。
  `fqr-fast`(`effort=0`)は {{RT('fqr-fast')}} で、qrscan の最良設定と同水準です。
  **fqr はこの写真の失敗例を見ながら調整している**ので、未知の写真での差はこれより小さいはずです。
- **速度**:シンボルが 1 個はっきり写った画像を「1 個だけ」読むなら、VGA で fqr {{ms(V('VGA 640x480, 5 px','single','fqr'))}}・neonqr {{ms(V('VGA 640x480, 5 px','single','neonqr'))}}・zxing-cpp {{ms(V('VGA 640x480, 5 px','single','zxing-cpp'))}}、
  FHD では fqr {{ms(V('FHD 1920x1080, 8 px','single','fqr'))}} が最速です。「全部探す」設定では VGA で fqr {{ms(V('VGA 640x480, 5 px','all','fqr'))}} 対 neonqr {{ms(V('VGA 640x480, 5 px','all','neonqr'))}}。
  **シンボルのない画像と難しい画像では fqr は遅く**、VGA・シンボルなしで {{ms(V('VGA 640x480, no symbol','single','fqr'))}}(`effort=0` で {{ms(V('VGA 640x480, no symbol','single','fqr-fast'))}})、
  実写の中央値で {{ms(Rmed('fqr'))}} 対 qrscan {{ms(Rmed('qrscan'))}}・zxing-cpp {{ms(Rmed('zxing-cpp'))}}、合成スイート平均で {{ms(Qms('fqr'))}} 対 qrscan {{ms(Qms('qrscan'))}}・neonqr {{ms(Qms('neonqr'))}} です。
  neonqr は `-march=native` ビルドである点にも注意してください。
- **複数フレーム**:後半 4 条件は、結果を見る前に決めて後から足した、より厳しい条件です。fqr の融合は、格子合わせができたフレームはモジュール値を、
  できないフレームは位置合わせした画像そのものを平均します。
- **誤読**:正解の分かる計測(合成スイープ {{Sn()}} ケース、合成スイート 2 種、Suite A、複数フレーム 450 ケース)で、全デコーダとも 0 件でした。
  実写は正解の文字列がないため数えていません(ラベルの外に返された結果は全デコーダ 0 件)。コーデック単体のゴミ入力試験などは [REVIEW.md](REVIEW.md) を参照。
- 合成画像の誤り訂正レベルは M、バージョンは 2〜3(1 行だけ 10)です。別バージョン・別レベルでの確認は [REVIEW.md](REVIEW.md) の監査結果にあります。
