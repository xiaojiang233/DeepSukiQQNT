import { SukiSurface, SukiCapsule } from "../components/SukiGlass";
import { ExternalLink, GitCommitHorizontal, Code2 } from "lucide-react";
import qqntIcon from "../assets/qqnt-icon.png";
import { useStatus } from "../app/StatusContext";
import { Panel } from "../components/Ui";
import packageInfo from "../../package.json";

const repository = "https://github.com/xiaojiang233/DeepSukiQQNT";
const qsignRepository = "https://github.com/xiaojiang233/DeepSuki-QSign";

export function AboutPage() {
  const { status } = useStatus();
  const commit = /^[a-f0-9]{40}$/i.test(__BUILD_COMMIT__) ? __BUILD_COMMIT__ : "";
  return (
    <div className="about-page">
      <SukiSurface className="about-intro panel">
        <img src={qqntIcon} alt="DeepSuki QQNT 图标" className="about-icon" />
        <div><h2><SukiCapsule>DeepSuki QQNT</SukiCapsule></h2><p>QQNT 的 OneBot 服务与管理控制台。</p></div>
      </SukiSurface>
      <Panel title="版本与构建">
        <dl className="about-details">
          <div><dt>QQNT 主程序</dt><dd>{status?.version?.app_version ?? "未获取"}</dd></div>
          <div><dt>OneBot 协议</dt><dd>{status?.version?.protocol_version ?? "未获取"}</dd></div>
          <div><dt>WebUI 版本</dt><dd>{packageInfo.version}</dd></div>
          <div><dt>WebUI 源码提交</dt><dd>{commit ? <a href={`${repository}/commit/${commit}`} target="_blank" rel="noreferrer"><GitCommitHorizontal size={16} aria-hidden="true" /><code>{commit.slice(0, 12)}</code><ExternalLink size={14} aria-hidden="true" /></a> : "未提供"}{commit && __BUILD_DIRTY__ && <span className="about-dirty">含未提交的改动</span>}</dd></div>
        </dl>
      </Panel>
      <Panel title="项目仓库">
        <div className="about-repositories">
          <a className="about-repository" href={repository} target="_blank" rel="noreferrer"><Code2 size={19} aria-hidden="true" /><span><strong>DeepSuki QQNT</strong><small>github.com/xiaojiang233/DeepSukiQQNT</small></span><ExternalLink size={16} aria-hidden="true" /></a>
          <a className="about-repository" href={qsignRepository} target="_blank" rel="noreferrer"><Code2 size={19} aria-hidden="true" /><span><strong>DeepSuki-QSign</strong><small>github.com/xiaojiang233/DeepSuki-QSign</small></span><ExternalLink size={16} aria-hidden="true" /></a>
        </div>
      </Panel>
    </div>
  );
}
