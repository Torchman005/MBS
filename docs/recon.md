# 侦察记录:终末地(Endfield)客户端资产格式

只记录本机实测到的字节级事实,不含任何游戏资产内容。

## 目标环境

| 项 | 值 | 依据 |
|---|---|---|
| 引擎 | Unity 2021.3.34f5 | `Endfield_Data/globalgamemanagers` 内字符串 |
| 脚本后端 | il2cpp | `GameAssembly.dll` 293 MB、`Endfield_Data/il2cpp_data` |
| 反作弊 | AntiCheatExpert | 安装目录 `AntiCheatExpert/` |
| 资产总量 | 67 GB / 1235 文件 | `StreamingAssets/VFS` 递归统计 |
| 数据目录 | `Endfield_Data/StreamingAssets/VFS/<8位大写hex>/` | 27 个分片目录 |

## 文件类型

| 后缀 | 数量 | 作用(推测) |
|---|---|---|
| `.chk` | 1217 | 数据块,单文件最大 1.61 GB |
| `.blc` | 18 | 块索引表,最大 32.8 MB |

## 字节级实测

**`.chk` 头**

```
000000 3a 29 78 44 5c 9d 03 00 25 44 fa 80 59 0c 1f 45
       ^^^^^^^^^^^ ^^^^^^^^^^^
       ": ) x D"   uint32 LE = 0x00039d5c
```

- magic `3a 29 78 44` 即 ASCII `:)xD`,四个字节固定。
- 紧随其后 4 字节小端整数,同一分片的不同文件取值不同(实测 `0x39d5c`、`0x0a9634`),含义待定(块数 / 原始长度 / 版本)。
- 偏移 8 之后是高熵数据,头部不含 `UnityFS` / `UnityWeb` / `CAB-` 等 Unity 容器魔数。

**`.blc` 头**

```
000000 03 00 00 00 b6 57 c5 55 53 37 73 7f 54 63 8a 66
       ^^^^^^^^^^^ ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
       uint32 = 3  高熵
```

**`index_main.json` / `index_initial.json`**

- 字符集只含 `A–Z a–z 0–9 + /` 与换行,是标准 base64。
- base64 解码后仍是高熵字节(解码首字节 `bc 95 dc d8 bd e1 98 b6 …`),不是 JSON、不是明文 protobuf。
- 结论:VFS 索引本身被加密,不是单纯压缩。

## 尚未确认

1. 高熵数据是压缩(高压缩比 zstd/LZ4 也会像随机数)还是加密。判定方法:找同一 `.chk` 内重复片段的熵分布,或用 `3a 29 78 44` 之后的 4 字节当原始长度做解压试错。
2. 加密算法与密钥位置。候选:`GameAssembly.dll`、`HGP.dll`、`EndfieldBase.dll`。
3. `.blc` 与 `.chk` 的对应关系(是否 `.blc` 记录偏移+长度+校验)。
4. 人物模型所在的具体资产名(需要索引可读后才能定位)。

## 本机工具链

| 项 | 状态 |
|---|---|
| MinGW-w64 g++ | 8.1.0 (`D:/mingw64/bin`),`make` / `mingw32-make` 可用 |
| D3D11 开发文件 | `d3d11.h`、`dxgi1_2.h`、`libd3d11.a` 齐全 |
| MSVC / cmake / ninja | 缺失 |
| Python | 3.13.5 (Anaconda) |

渲染层因此按 MinGW-w64 + D3D11 设计,构建脚本用 `make`,不引入 MSVC/CMake 依赖。

## 派生约束

- 67 GB 资产必须留在游戏目录,仓库里只放解析代码与工具,`.gitignore` 已排除 `*.chk`、`*.blc`、`/assets/`、`/extracted/`。
- 运行时按需读取游戏目录,由本地配置文件指向安装路径,该配置不入库。
