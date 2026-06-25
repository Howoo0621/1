# Git / GitHub / Linear 速查表（新人版）

> 面向第一次用 git/GitHub/Linear 的同学。命令保留英文，讲解用中文。
> 看不懂时记住一句话：**先 `git status` 看现状，再决定下一步。** 它几乎不会出错，还会提示你接下来能做什么。

---

## 0. 先搞懂几个概念

| 名词 | 一句话解释 |
|------|------------|
| **Git** | 装在你电脑上的版本控制工具，记录代码每一次改动。本地运行，不联网也能用。 |
| **GitHub** | 放在云端的 git 仓库托管平台，团队在上面共享代码、做 Code Review。 |
| **Repository（repo，仓库）** | 一个项目的全部代码 + 完整历史。分**本地仓库**（你电脑上）和**远程仓库**（GitHub 上，通常叫 `origin`）。 |
| **Commit（提交）** | 一次改动的快照，带一句说明。是历史里的一个"存档点"。 |
| **Branch（分支）** | 一条独立的开发线。你在自己的分支上改东西，不影响别人和主干。 |
| **`main`（主分支）** | 团队的稳定主干。**不要直接往 main 上提交**，永远开新分支 → 提 PR 合进去。 |
| **Remote（远程）** | 远程仓库的别名，默认叫 `origin`，指向 GitHub 上那份。 |
| **Pull Request（PR）** | 在 GitHub 上发起的"请把我的分支合进 main"的请求，供他人 Review。 |
| **Linear** | 任务/issue 管理工具。你的活儿（要做什么）写在 Linear，代码（怎么做的）放在 GitHub。 |

**心智模型：** 工作目录（你正在编辑的文件）→ `git add` → 暂存区（staging）→ `git commit` → 本地仓库 → `git push` → 远程仓库（GitHub）。

```
 你改的文件          git add        暂存区        git commit      本地历史      git push      GitHub
[working dir] ───────────────▶ [staging] ───────────────▶ [local repo] ───────────────▶ [origin]
                                                          git pull / fetch ◀───────────────
```

---

## 1. 一次性配置（装好后只做一次）

```bash
# 安装后设置身份（每次 commit 都会带上）
git config --global user.name  "Your Name"
git config --global user.email "you@example.com"

# 设默认主分支名为 main、合理的 pull 行为
git config --global init.defaultBranch main
git config --global pull.rebase false   # pull 时用 merge（新手更直观）

# 推荐：装 GitHub CLI，PR 操作更方便（可选）
#   macOS: brew install gh
gh auth login                            # 按提示用浏览器登录授权
```

认证方式二选一：

- **HTTPS（最简单）**：`git clone https://github.com/<org>/<repo>.git`，第一次 push 会让你登录 / 贴 token。
- **SSH**：生成密钥 `ssh-keygen -t ed25519 -C "you@example.com"`，把 `~/.ssh/id_ed25519.pub` 内容贴到 GitHub → Settings → SSH keys，之后用 `git@github.com:<org>/<repo>.git`。

---

## 2. 拿到代码（每个项目做一次）

```bash
git clone <仓库地址>          # 把远程仓库下载到本地，自动建好 origin
cd <仓库目录>
git status                    # 确认在 main 分支、干净状态
```

---

## 3. 标准日常工作流（背下来就够用 90%）

```bash
# 1) 开工前，先把 main 更新到最新
git checkout main
git pull

# 2) 从最新的 main 开一条自己的分支
git checkout -b feat/short-description    # 见下方分支命名规范

# 3) 改代码……然后看看动了哪些
git status
git diff                                  # 看具体改了什么内容

# 4) 把改动加入暂存区
git add <文件>                            # 加指定文件
git add .                                 # 加当前目录下全部改动

# 5) 提交（写清楚做了什么）
git commit -m "feat: 一句话说明这次改了什么"

# 6) 推到 GitHub（第一次推新分支要带 -u）
git push -u origin feat/short-description
# 之后同一分支再推，直接：
git push

# 7) 在 GitHub 上发起 Pull Request（见第 8 节），等 Review → 合并
```

---

## 4. Branch（分支）

```bash
git branch                       # 列出本地分支，* 标记当前所在
git branch -a                    # 连远程分支一起列
git checkout -b <name>           # 新建并切换到该分支（最常用）
git switch -c <name>             # 同上的新写法（git 2.23+）
git checkout <name>              # 切到已存在的分支
git switch <name>                # 同上的新写法
git branch -d <name>             # 删除已合并的本地分支
git branch -D <name>            # 强制删除（未合并也删，慎用）
git push origin --delete <name>  # 删除远程分支
```

**分支命名规范（建议团队统一）：**

| 类型 | 前缀 | 例子 |
|------|------|------|
| 新功能 | `feat/` | `feat/can-overcurrent-test` |
| 修 bug | `fix/` | `fix/uart-parse-crash` |
| 文档 | `docs/` | `docs/git-cheatsheet` |
| 重构 | `refactor/` | `refactor/motor-ctrl` |

> 用 Linear 时，直接复制 Linear issue 提供的分支名最省事（见第 9 节）。

---

## 5. checkout / switch（切换 & 还原）

```bash
git switch <branch>              # 切分支（新写法，推荐）
git checkout <branch>            # 切分支（老写法，仍可用）
git checkout -- <文件>           # 丢弃某文件还没 add 的改动（还原成上次 commit）
git restore <文件>               # 同上的新写法
git checkout <commit> -- <文件>  # 把某文件还原到指定历史版本
```

> 记忆：`switch` 管分支，`restore` 管文件——新版 git 把 `checkout` 拆成这两个，更不容易搞混。

---

## 6. commit（提交）

```bash
git add <文件>                   # 选择要提交的内容
git commit -m "type: 简短说明"   # 提交并写说明
git commit                       # 不带 -m 会打开编辑器写多行说明
git commit --amend               # 修改"上一次"提交（改说明或补文件）—— 只在还没 push 时用
```

**提交信息规范（Conventional Commits，推荐）：** `type: 说明`

| type | 含义 |
|------|------|
| `feat` | 新功能 |
| `fix` | 修 bug |
| `docs` | 只改文档 |
| `test` | 加/改测试 |
| `refactor` | 重构（不改行为） |
| `chore` | 杂项（构建、依赖等） |

例：`feat: add HIL test for CONFIG persistence across power cycle`

**好提交的习惯：** 一次提交只做一件事；说明写"为什么 / 做了什么"，别写"改了点东西"。

---

## 7. push / pull / fetch / merge

```bash
# 上传你的提交到 GitHub
git push -u origin <branch>      # 第一次推新分支（建立追踪关系）
git push                         # 之后再推

# 下载并合并别人的更新
git fetch                        # 只下载远程更新，不动你的代码（先看再说）
git pull                         # = fetch + merge，下载并合并到当前分支

# 合并分支
git checkout main
git merge <branch>               # 把 <branch> 合并进 main（一般在 PR 里点按钮完成，少手动做）
```

**`fetch` vs `pull`：** `fetch` 只把远程改动拉到本地"备份区"，让你先看；`pull` 直接拉下来并合进当前分支。不确定时先 `fetch` 再 `git log origin/main` 看看。

**保持分支跟上 main（开发期间 main 有更新时）：**

```bash
git checkout main && git pull        # 先更新 main
git checkout <你的分支>
git merge main                       # 把最新 main 合进你的分支，解决冲突
```

---

## 8. Pull Request（PR）—— 在 GitHub 上合并代码的正道

流程：**推分支 → 开 PR → Review → 合并 → 删分支**。

**用网页：** push 后打开仓库页面，会出现 "Compare & pull request" 按钮 → 点开 → 填标题和说明（写清楚改了什么、怎么测的、关联哪个 Linear issue）→ 指定 Reviewer → Create。

**用 GitHub CLI（更快）：**

```bash
gh pr create --fill              # 用提交信息自动填标题/正文
gh pr create -t "标题" -b "说明" # 手动填
gh pr view --web                 # 在浏览器打开当前分支的 PR
gh pr status                     # 看与你相关的 PR 状态
gh pr checkout <PR编号>          # 把别人的 PR 拉到本地试跑/Review
```

**PR 礼仪：**
- 标题清楚，正文说明"做了什么 + 为什么 + 怎么验证的"。
- PR 尽量小、聚焦一件事，Review 更快。
- Reviewer 提了意见 → 在本地改 → 再 `git commit` + `git push`，PR 会**自动更新**，无需重开。
- CI（自动测试）必须绿。合并后删掉分支（GitHub 上有按钮，或 `git push origin --delete <branch>`）。
- 合并方式常见 **Squash and merge**（把整条分支压成一个提交合进 main），按团队约定来。

---

## 9. Linear 用法

Linear 管"做什么"，GitHub 管"怎么做"。两者通过分支名 / PR 链接打通。

**基本概念：**

| 名词 | 含义 |
|------|------|
| **Issue** | 一个任务/工单，有唯一编号，如 `ENG-123`（前缀是团队代号）。 |
| **Status（状态）** | 任务进度，典型流转：`Backlog → Todo → In Progress → In Review → Done`。 |
| **Assignee** | 负责人（把任务指给自己）。 |
| **Cycle / Project** | 迭代周期 / 所属项目，用来分组排期。 |
| **Priority / Estimate** | 优先级 / 工作量估点。 |

**日常用法：**
1. 从分到自己名下的 issue 开工，先把状态拖到 **In Progress**。
2. 在 issue 右侧（或快捷键 **`Cmd/Ctrl + Shift + .`**）**Copy git branch name** —— 复制 Linear 给的标准分支名，形如 `your-name/eng-123-short-title`。
3. 用这个名字开分支：`git checkout -b your-name/eng-123-short-title`。
4. 开 PR 后，Linear 检测到分支/PR 里的 issue 编号，会**自动把 issue 关到 In Review**；PR 合并后**自动置为 Done**（需开启 GitHub↔Linear 集成）。

**常用快捷键（在 Linear 里按 `?` 看全部）：**

| 快捷键 | 作用 |
|--------|------|
| `C` | 新建 issue |
| `Cmd/Ctrl + K` | 命令面板（几乎能干所有事） |
| `A` | 改 Assignee（指派） |
| `S` | 改 Status（状态） |
| `P` | 改 Priority（优先级） |
| `Cmd/Ctrl + Shift + .` | 复制 git 分支名 |

---

## 10. Git ↔ Linear 联动（让任务自动流转）

只要在**分支名、提交信息或 PR 标题/正文**里带上 issue 编号（如 `ENG-123`），Linear 就能自动关联：

```bash
# 分支名带编号（推荐直接用 Linear 复制的那个）
git checkout -b alex/eng-123-add-overcurrent-test

# 提交信息里提到编号
git commit -m "feat: add overcurrent HIL test (ENG-123)"
```

- PR 处于打开/Review → Linear issue 自动到 **In Review**。
- PR 合并 → issue 自动到 **Done**。
- 在 PR 正文写 `Fixes ENG-123` / `Closes ENG-123`，合并时会自动关闭对应任务。

---

## 11. 紧急情况急救包

```bash
# 我还没 add，想丢弃某个文件的改动
git restore <文件>

# 我 add 了但还没 commit，想撤出暂存区（改动还在）
git restore --staged <文件>

# 撤销上一次 commit，但保留改动在工作区（最常用的"提早了"补救）
git reset --soft HEAD~1

# 我在错的分支上改了东西，还没 commit —— 临时存起来再切分支
git stash                     # 把当前改动收进抽屉，工作区变干净
git switch <对的分支>
git stash pop                 # 把改动拿回来

# 看历史 / 找回东西
git log --oneline --graph     # 简洁的提交历史图
git reflog                    # 记录你做过的每一步，误删分支/commit 后能从这里找回
```

**合并冲突（merge conflict）怎么办：**
1. `git pull` 或 `git merge` 后看到 `CONFLICT` 提示，别慌。
2. `git status` 看哪些文件冲突。
3. 打开冲突文件，会看到这样的标记，手动改成正确内容并删掉标记：
   ```
   <<<<<<< HEAD
   你这边的内容
   =======
   对方分支的内容
   >>>>>>> branch-name
   ```
4. 改完：`git add <文件>` → `git commit`（merge 的话会自动给个提交信息）。
5. 拿不准就问人，**不要乱删别人的代码**。

> **铁律：** 任何"危险"操作（`reset --hard`、`push --force`、删分支）前，先 `git status` + `git log --oneline` 确认现状；不确定就先问，再动手。

---

## 12. 命令速查表

| 我想…… | 命令 |
|--------|------|
| 看当前状态 | `git status` |
| 看改了什么 | `git diff` |
| 更新 main | `git checkout main && git pull` |
| 开新分支 | `git checkout -b <name>` |
| 切分支 | `git switch <name>` |
| 暂存改动 | `git add .` |
| 提交 | `git commit -m "type: 说明"` |
| 首次推分支 | `git push -u origin <name>` |
| 再次推送 | `git push` |
| 拉取更新 | `git pull` |
| 只下载不合并 | `git fetch` |
| 合并分支 | `git merge <name>` |
| 看历史 | `git log --oneline --graph` |
| 开 PR | `gh pr create --fill` |
| 丢弃未暂存改动 | `git restore <文件>` |
| 撤出暂存区 | `git restore --staged <文件>` |
| 临时收起改动 | `git stash` / `git stash pop` |
| 后悔药（看操作历史） | `git reflog` |

---

**遇事不决三件套：`git status` → `git log --oneline` → 问同事。** 这份表覆盖日常 95% 的场景，剩下的边查边学就好。
